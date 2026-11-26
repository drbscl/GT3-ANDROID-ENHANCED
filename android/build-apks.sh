#!/usr/bin/env bash
set -euo pipefail

usage() {
    cat <<'EOF'
Usage: android/build-apks.sh VERSION VERSION_CODE [--publish NOTES_FILE [--preview]]

Build debug and signed release APKs for ARM64 and ARMv7. Without --publish,
this only writes local artifacts. Publishing requires the commit on GitHub main.

Environment overrides: GRADLE, ANDROID_HOME (or ANDROID_SDK_ROOT),
GT3_KEYSTORE, GT3_KEY_ALIAS, GT3_KEYSTORE_PASS_FILE.
EOF
}

die() { printf 'error: %s\n' "$*" >&2; exit 1; }

if [[ ${1:-} == --help ]]; then usage; exit 0; fi
if (( $# < 2 )); then usage >&2; exit 2; fi
version=$1
code=$2
shift 2
[[ $version =~ ^(0|[1-9][0-9]{0,8})\.(0|[1-9][0-9]{0,8})\.(0|[1-9][0-9]{0,8})$ ]] ||
    die 'VERSION must be X.Y.Z with at most nine digits per component.'
[[ $code =~ ^[1-9][0-9]{0,9}$ ]] && (( code <= 2100000000 )) || die 'VERSION_CODE must be 1–2100000000.'
notes=
preview=false
if (( $# )); then
    [[ $1 == --publish && $# -ge 2 ]] || die 'Expected --publish NOTES_FILE [--preview].'
    [[ -s $2 ]] || die "Release notes file is missing or empty: $2"
    notes=$(cd -- "$(dirname -- "$2")" && printf '%s/%s' "$PWD" "$(basename -- "$2")")
    shift 2
    if [[ ${1:-} == --preview ]]; then preview=true; shift; fi
    (( $# == 0 )) || die 'Unexpected arguments after release options.'
fi

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
sdk=${ANDROID_HOME:-${ANDROID_SDK_ROOT:-}}
[[ -n $sdk ]] || die 'Set ANDROID_HOME to the Android SDK.'
tools=$sdk/build-tools/35.0.0
signer=$tools/apksigner
aapt=$tools/aapt2
align=$tools/zipalign
gradle=${GRADLE:-gradle}
command -v "$gradle" >/dev/null || die 'Install Gradle 8.13 or set GRADLE to its executable.'
for tool in "$signer" "$aapt" "$align"; do
    [[ -x $tool ]] || die "Install Android build-tools 35.0.0: missing $tool"
done
export ANDROID_HOME=$sdk
key_dir=$HOME/.config/gt3-android
key=${GT3_KEYSTORE:-$key_dir/release.p12}
alias=${GT3_KEY_ALIAS:-gt3-android}
pass=${GT3_KEYSTORE_PASS_FILE:-$key_dir/release.pass}
[[ -r $key && -s $pass ]] || die 'Provide the existing release keystore and password file (see android/README.md).'

repo=drbscl/GT3-ANDROID-ENHANCED
tag=v$version
if [[ -n $notes ]]; then
    command -v gh >/dev/null || die 'Install and authenticate the GitHub CLI to publish.'
    [[ -z $(git -C "$root" status --porcelain) ]] || die 'Commit all source changes before publishing.'
    commit=$(git -C "$root" rev-parse HEAD)
    pushed=$(gh api "repos/$repo/git/ref/heads/main" --jq .object.sha)
    [[ $commit == "$pushed" ]] || die 'Push this commit to GitHub main before publishing.'
    if gh release view "$tag" --repo "$repo" >/dev/null 2>&1; then
        die "GitHub release $tag already exists. Use a new version."
    fi
fi

"$gradle" -p "$root/android" -Pgt3PackageGame=true -Pgt3SplitApks=true \
    "-Pgt3VersionName=$version" "-Pgt3VersionCode=$code" :app:assembleDebug :app:assembleRelease

apk_dir=$root/android/app/build/outputs/apk
scratch=$(mktemp -d "${TMPDIR:-/tmp}/gt3-apks.XXXXXXXX")
trap 'rm -rf -- "$scratch"' EXIT
abis=(arm64-v8a armeabi-v7a)
assets=()
certificate() { "$signer" verify --print-certs "$1" | awk '/certificate SHA-256 digest:/ {print $NF}'; }

for abi in "${abis[@]}"; do
    debug=$apk_dir/debug/app-$abi-debug.apk
    unsigned=$apk_dir/release/app-$abi-release-unsigned.apk
    asset=app-$abi-release.apk
    signed=$scratch/$asset
    "$signer" verify "$debug"
    "$signer" sign --ks "$key" --ks-key-alias "$alias" --ks-pass "file:$pass" --out "$signed" "$unsigned"
    "$align" -c -P 16 4 "$signed"
    badging=$("$aapt" dump badging "$signed")
    apk_package=$(printf '%s\n' "$badging" | awk '/^package:/ {print; exit}')
    [[ $apk_package == "package: name='org.gt3enhanced.android' versionCode='$code' versionName='$version'"* ]] ||
        die "Unexpected package or version for $abi: $apk_package"
    printf '%s\n' "$badging" | grep -Fx "native-code: '$abi'" >/dev/null
    if printf '%s\n' "$badging" | grep -Eq '^application-(debuggable|testOnly)'; then
        die "Release APK is debuggable or test-only: $abi"
    fi
    libs=$(unzip -Z1 "$signed" | grep '^lib/' | LC_ALL=C sort)
    expected=$(printf 'lib/%s/libgt3_android_game_session.so\nlib/%s/libgt3_android_launcher.so' "$abi" "$abi")
    [[ $libs == "$expected" ]] || die "Unexpected native libraries in $asset."
    "$signer" verify "$signed"
    assets+=("$apk_dir/release/$asset")
done

if [[ -n $notes ]]; then
    previous=$(gh release list --repo "$repo" --limit 100 --json tagName,isDraft \
        --jq '[.[] | select(.isDraft == false and (.tagName | test("^(android-)?v[0-9]+\\.[0-9]+\\.[0-9]+$")))][0].tagName // empty')
    if [[ -n $previous ]]; then
        gh release download "$previous" --repo "$repo" --pattern 'app-arm64-v8a-release.apk' --output "$scratch/previous.apk"
        current_cert=$(certificate "$scratch/app-arm64-v8a-release.apk")
        [[ -n $current_cert && $current_cert == "$(certificate "$scratch/previous.apk")" ]] ||
            die "Release signing key does not match $previous; existing installs could not update."
        previous_code=$("$aapt" dump badging "$scratch/previous.apk" | awk -F"'" '/^package:/ {print $4}')
        [[ $previous_code =~ ^[1-9][0-9]*$ ]] && (( code > previous_code )) ||
            die "VERSION_CODE must be higher than $previous ($previous_code)."
        previous_version=${previous#android-}
        previous_version=${previous_version#v}
        IFS=. read -r major minor patch <<< "$version"
        IFS=. read -r old_major old_minor old_patch <<< "$previous_version"
        (( major > old_major || (major == old_major && (minor > old_minor || (minor == old_minor && patch > old_patch))) )) ||
            die "VERSION must be higher than $previous_version."
    fi
fi

for asset in "${assets[@]}"; do mv -- "$scratch/${asset##*/}" "$asset"; done
printf 'Built:\n'
for abi in "${abis[@]}"; do printf '%s\n' "$apk_dir/debug/app-$abi-debug.apk"; done
printf '%s\n' "${assets[@]}"

if [[ -n $notes ]]; then
    flags=(--latest)
    if [[ $preview == true ]]; then flags=(--prerelease --latest=false); fi
    gh release create "$tag" "${assets[@]}" --repo "$repo" --target "$commit" \
        --title "GT3 Android Enhanced $version" --notes-file "$notes" --draft --prerelease="$preview"
    for asset in "${assets[@]}"; do
        sha=$(shasum -a 256 "$asset" | awk '{print $1}')
        uploaded=$(gh release view "$tag" --repo "$repo" --json assets \
            --jq ".assets[] | select(.name == \"${asset##*/}\" and .state == \"uploaded\") | .digest")
        [[ $uploaded == "sha256:$sha" ]] || die "Upload verification failed for ${asset##*/}. Release left as a draft."
    done
    gh release edit "$tag" --repo "$repo" --draft=false "${flags[@]}"
fi
