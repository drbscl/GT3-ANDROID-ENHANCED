package org.gt3enhanced.android;

import android.app.Activity;
import android.content.Context;
import android.content.res.Configuration;
import android.content.res.Resources;

import java.util.Locale;

/** Keeps the Android resource locale and the native [Interface] setting in step. */
final class LauncherInterfaceLocale {
    private static final String SECTION = "Interface";
    private static final String KEY = "Language";
    // Same order and profile values as the shared platform/ui_text.cpp catalogue.
    private static final String[] VALUES = {
            "auto", "english", "french", "german", "italian", "spanish", "japanese", "russian", "portuguese_br", "polish"
    };
    private static final String[] TAGS = {"", "en", "fr", "de", "it", "es", "ja", "ru", "pt-BR", "pl"};

    private LauncherInterfaceLocale() {}

    static String systemLanguageTag() {
        return Resources.getSystem().getConfiguration().getLocales().get(0).toLanguageTag();
    }

    // Call after the launcher profile path is initialized, before inflating any UI.
    static Context wrap(Context base) {
        int setting = selected();
        if (setting == 0) {
            return base;
        }
        Configuration configuration = new Configuration(base.getResources().getConfiguration());
        configuration.setLocale(Locale.forLanguageTag(TAGS[setting]));
        return base.createConfigurationContext(configuration);
    }

    static void addOption(LauncherSettings.Page page) {
        Activity activity = (Activity) page.context();
        CharSequence[] labels = new CharSequence[VALUES.length];
        int automatic = 1;
        String systemLanguage = Locale.forLanguageTag(systemLanguageTag()).getLanguage();
        for (int i = 1; i < TAGS.length; i++) {
            Locale locale = Locale.forLanguageTag(TAGS[i]);
            String name = locale.getDisplayName(locale);
            int first = name.offsetByCodePoints(0, 1);
            labels[i] = name.substring(0, first).toUpperCase(locale) + name.substring(first);
            if (locale.getLanguage().equals(systemLanguage)) {
                automatic = i;
            }
        }
        int current = selected();
        labels[0] = activity.getString(R.string.language_auto_value, labels[automatic]);
        page.choice(R.string.opt_interface_language, current, labels, next -> {
            if (next != current && LauncherProfile.save(activity, SECTION, KEY, VALUES[next])) {
                activity.recreate();
            }
        });
    }

    private static int selected() {
        String value = LauncherProfile.read(SECTION, KEY, "auto");
        for (int i = 1; i < VALUES.length; i++) {
            if (VALUES[i].equalsIgnoreCase(value)) {
                return i;
            }
        }
        return 0;
    }
}
