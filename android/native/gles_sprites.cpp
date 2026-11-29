#include "gles_sprites.h"

#include "platform/log.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <sys/system_properties.h>
#include <utility>

namespace {

bool replace_uniform_data(float *current, const float *next, std::size_t bytes)
{
    if (std::memcmp(current, next, bytes) == 0)
        return false;
    std::memcpy(current, next, bytes);
    return true;
}

constexpr const char *kVertex = R"(#version 300 es
precision highp float;
precision highp int;
layout(location = 0) in uvec2 firstXY;
layout(location = 1) in uvec2 lastXY;
layout(location = 2) in vec4 lastRGBA;
layout(location = 3) in uvec2 firstUV;
layout(location = 4) in uvec2 lastUV;
layout(location = 5) in uint lastZ;
layout(location = 6) in vec4 clipPosition;
layout(location = 7) in vec2 clipST;
layout(location = 8) in vec4 clipColor;
layout(location = 9) in vec2 clipFogHide;
uniform bool projected;
uniform vec4 gsTransform;
uniform vec2 gsPixelCenter;
uniform vec2 gsDesignScale;
uniform vec2 gsDepth;
uniform highp sampler2D flareStrip;
uniform ivec2 flarePixel; // y < 0: ordinary projected geometry
out vec4 color;
flat out vec4 flatColor;
out vec2 texel;
out vec2 fogHide;
void main() {
    if (projected) {
        vec4 vertexColor = clipColor;
        gl_Position = clipPosition;
        if (flarePixel.y >= 0) {
            int visibility = int(round(texelFetch(flareStrip, flarePixel, 0).r * 255.0));
            if (visibility == 0)
                gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
            int alpha = int(round(vertexColor.a * 255.0));
            vertexColor.a = float(alpha * visibility / 255) / 255.0;
        }
        texel = clipST;
        color = vertexColor * clipPosition.w;
        flatColor = vertexColor;
        fogHide = clipFogHide * clipPosition.w;
        return;
    }
    uvec2 xy = uvec2((gl_VertexID & 1) == 0 ? firstXY.x : lastXY.x,
                     (gl_VertexID & 2) == 0 ? firstXY.y : lastXY.y);
    vec2 windowPx = (vec2(xy) - gsTransform.xy) * (1.0 / 16.0) + gsPixelCenter;
    float z = min(float(lastZ) * gsDepth.x, gsDepth.y);
    gl_Position = vec4(windowPx * gsTransform.zw + vec2(-1.0, 1.0), 2.0 * z - 1.0, 1.0);
    color = flatColor = lastRGBA;
    fogHide = vec2(255.0, 0.0);
    uvec2 uv = uvec2((gl_VertexID & 1) == 0 ? firstUV.x : lastUV.x,
                     (gl_VertexID & 2) == 0 ? firstUV.y : lastUV.y);
    vec2 delta = vec2(lastXY) - vec2(firstXY);
    vec2 duv = vec2(lastUV) - vec2(firstUV);
    vec2 slope = vec2(delta.x != 0.0 ? duv.x / delta.x : 0.0,
                      delta.y != 0.0 ? duv.y / delta.y : 0.0);
    texel = vec2(uv) * (1.0 / 16.0) + slope * (gsPixelCenter - 0.5 * gsDesignScale);
}
)";

constexpr const char *kModelVertex = R"(#version 300 es
precision highp float;
precision highp int;
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 position2;
layout(location = 2) in vec3 normal;
layout(location = 3) in vec3 normal2;
layout(location = 4) in vec2 st;
layout(location = 5) in vec2 st2;
layout(location = 6) in vec4 rgbaBytes;
layout(location = 7) in vec4 rgbaBytes2;
uniform mat4 modelMatrix;
uniform vec4 modelParams[6];
uniform ivec4 modelMode; // light, specular exponent, vertex format, fog enabled
uniform vec4 modelLight[16];
out vec4 color;
flat out vec4 flatColor;
out vec2 texel;
out vec2 fogHide;

// In the same order as GlesSprites::ModelLight.
const int Diffuse = 1, Spec2 = 2, Spec4 = 3, Constant = 4;
const int Local = 5, EnvSphere = 6, EnvPanorama = 7;

vec4 specular(vec4 x) {
    vec4 x2 = x*x, x4 = x2*x2;
    if (modelMode.y == 4)
        return x4;
    vec4 x8 = x4*x4;
    return modelMode.y == 8 ? x8 : x8*x8;
}

void main() {
    vec4 modelHide = modelParams[4]; // xyz center, hide mode
    vec4 modelMorph = modelParams[5]; // xyz hide half-size, morph weight
    vec3 p = position, n = normal;
    vec2 uv = st;
    vec4 c = rgbaBytes;
    if (modelMode.z == 1 || modelMode.z == 2) { // FMT_MORPH_COLOR / FMT_MORPH_FLOAT
        p += (position2 - p) * modelMorph.w;
        n += (normal2 - n) * modelMorph.w;
        uv += (st2 - uv) * modelMorph.w;
        if (modelMode.z == 1)
            c = trunc(c + (rgbaBytes2 - c) * modelMorph.w);
    }
    float hide = 0.0;
    if (modelHide.w == 2.0)
        hide = 2.0;
    else if (modelHide.w != 0.0 && all(lessThanEqual(abs(p - modelHide.xyz), modelMorph.xyz)))
        hide = 1.0;

    int light = modelMode.x;
    if (light == Diffuse || light == Spec2 || light == Spec4) {
        vec4 d = max(vec4(0.0), modelLight[0]*n.x + modelLight[1]*n.y + modelLight[2]*n.z);
        if (light == Spec2)
            d.zw = specular(d).zw;
        c = modelLight[3] + modelLight[4]*d.x + modelLight[5]*d.y + modelLight[6]*d.z + modelLight[7]*d.w;
        if (light == Spec4) {
            vec4 s = specular(max(vec4(0.0), modelLight[8]*n.x + modelLight[9]*n.y + modelLight[10]*n.z));
            c += modelLight[11]*s.x;
            c += modelLight[12]*s.y;
            c += modelLight[13]*s.z;
            c += modelLight[14]*s.w;
            c = min(c, modelLight[15]);
        } else {
            c = min(c, modelLight[8]);
        }
    } else if (light == Constant) {
        c = min(c * modelLight[0] + modelLight[2], modelLight[1]);
    } else if (light == Local || light == EnvSphere || light == EnvPanorama) {
        vec3 v = p - modelLight[3].xyz;
        float vn = dot(v, n), iv = 1.0 / sqrt(max(dot(v, v), 1e-30));
        vec3 r = v - 2.0*vn*n;
        vec3 reflected = (r.x*modelLight[0].xyz + r.y*modelLight[1].xyz + r.z*modelLight[2].xyz) * iv;
        if (light == Local) {
            float s = specular(vec4(max(0.0, reflected.x))).x;
            c = vec4(modelLight[4].rgb * s, 128.0);
        } else {
            float x = reflected.x, y = reflected.y, z = reflected.z;
            if (light == EnvSphere) {
                float m = 0.5 / sqrt(max(x*x + y*y + (z + 1.0)*(z + 1.0), 1e-30));
                uv = vec2(0.5 + x*m, 0.5 - y*m);
            } else {
                float turn = 0.0;
                if (x != 0.0 || z != 0.0) {
                    if (x >= z)
                        turn = x >= -z ? z/x : 6.0 - x/z;
                    else
                        turn = x >= -z ? 2.0 - x/z : 4.0 + z/x;
                }
                uv = vec2(modelLight[0].w * turn + modelLight[1].w,
                          modelLight[2].w * (y*y*y + 2.0*y) + modelLight[3].w);
            }
            c *= modelLight[4] + modelLight[5]*min(vn*iv, 0.0);
        }
    }
    vec4 clip = p.x * modelMatrix[0] + p.y * modelMatrix[1] + p.z * modelMatrix[2] + modelMatrix[3];
    vec4 xy = modelParams[0]; // XY scales, then XY centers
    vec4 depth = modelParams[1]; // GS Z scale, center + overlay, clip Z scale, projZ enable
    vec4 projFog = modelParams[2]; // projZ A, B, fog center, scale
    vec3 texFog = modelParams[3].xyz; // texel dimensions, fog limit
    float w = clip.w;
    float gsZ = depth.w != 0.0 ? projFog.y + projFog.x*w : clip.z;
    gl_Position = vec4(clip.xy * xy.xy + w * xy.zw,
                       (gsZ * depth.x + w * depth.y) * depth.z - w, w);
    float fog = 255.0;
    if (modelMode.w != 0 && w != 0.0)
        fog = clamp(projFog.z + projFog.w * min(w, texFog.z) / w, 0.0, 255.0);

    // The GS truncates to bytes before interpolation. Multiplying by w
    // cancels perspective correction for Gouraud color, fog and hide, but
    // ST stays perspective-correct and flat color stays the kicking byte.
    c = trunc(clamp(c, 0.0, 255.0)) * (1.0 / 255.0);
    flatColor = c;
    color = c * w;
    fogHide = vec2(fog, hide) * w;
    texel = uv * texFog.xy;
}
)";

constexpr const char *kBase = "#version 300 es\n";
constexpr const char *kUploaded = "#version 300 es\n#define GT3_UPLOADED_TEXTURE\n";
constexpr const char *kUploadedNoDiscard = "#version 300 es\n"
    "#define GT3_UPLOADED_TEXTURE\n#define GT3_NO_DISCARD\n";
constexpr const char *kCopy = "#version 300 es\n#define GT3_DESTINATION_READ\n";
constexpr const char *kFetch = "#version 300 es\n"
    "#extension GL_EXT_shader_framebuffer_fetch : require\n"
    "#define GT3_DESTINATION_READ\n#define GT3_FRAMEBUFFER_FETCH\n";
constexpr const char *kFetchNoDiscard = "#version 300 es\n"
    "#extension GL_EXT_shader_framebuffer_fetch : require\n"
    "#define GT3_DESTINATION_READ\n#define GT3_FRAMEBUFFER_FETCH\n#define GT3_NO_DISCARD\n";
constexpr const char *kFetchUploaded = "#version 300 es\n"
    "#extension GL_EXT_shader_framebuffer_fetch : require\n"
    "#define GT3_DESTINATION_READ\n#define GT3_FRAMEBUFFER_FETCH\n#define GT3_UPLOADED_TEXTURE\n";
constexpr const char *kFetchUploadedNoDiscard = "#version 300 es\n"
    "#extension GL_EXT_shader_framebuffer_fetch : require\n"
    "#define GT3_DESTINATION_READ\n#define GT3_FRAMEBUFFER_FETCH\n#define GT3_UPLOADED_TEXTURE\n#define GT3_NO_DISCARD\n";

constexpr const char *kFragment = R"(
precision highp float;
precision highp int;
in vec4 color;
flat in vec4 flatColor;
uniform bool gouraud;
in vec2 texel;
in vec2 fogHide;
uniform vec4 fogColor;
uniform highp sampler2D tex;
uniform ivec4 tfx; // function, use alpha, full vertex colour, mag/min filter bits then anisotropic limit
#ifndef GT3_UPLOADED_TEXTURE
uniform ivec4 targetShape; // actual GS width/height, TEX0 width/height
uniform ivec4 replacementRegion;
uniform ivec4 targetFormat; // PSM, TEXA TA0, TA1, AEM
#endif
uniform ivec3 wrapU, wrapV; // mode, minimum/mask, maximum/fix
uniform ivec4 alphaTest; // gate, comparison, reference, force alpha high bit
uniform bool frame16;
#ifndef GT3_NO_DISCARD
uniform vec3 scanmask; // alternating row mask, native per GS pixel, native height
#endif
uniform highp sampler2D destination;
uniform ivec3 blendEquation; // A, B and D RGB selectors
uniform ivec3 blendFactor; // C selector (-1: off), FIX, implicit destination alpha
uniform ivec2 destinationOrigin;
uniform ivec2 destinationTest; // required DATE bit (-1: off), PABE
uniform uint destinationMask;
#ifdef GT3_FRAMEBUFFER_FETCH
layout(location = 0) inout highp vec4 rgba;
#else
layout(location = 0) out vec4 rgba;
#endif

int wrap(int coord, int size, ivec3 mode) {
    if (mode.x == 0) return coord & (size - 1);
    if (mode.x == 1) return clamp(coord, 0, size - 1);
    if (mode.x == 2) return min(min(max(coord, mode.y), mode.z), size - 1);
    return ((coord & mode.y) | mode.z) & (size - 1);
}

#ifndef GT3_UPLOADED_TEXTURE
// Address a native tap without moving it to the center of a GS texel. GS
// wrap/clamp and padded TEX0 regions still apply in their logical units.
int targetAxis(int p, int logicalSize, int gsSize, int nativeSize, float scale, ivec3 mode) {
    float gs = (float(p) + 0.5) / scale;
    int cell = int(floor(gs));
    int mapped = wrap(cell, logicalSize, mode);
    if (mapped >= gsSize) return -1;
    if (mapped == cell) return clamp(p, 0, nativeSize - 1);
    if (mode.x == 1 || mode.x == 2) {
        int upper = cell > mapped ? 1 : 0;
        return clamp(int(ceil(float(mapped + upper) * scale - 0.5)) - upper, 0, nativeSize - 1);
    }
    return clamp(int((float(mapped) + fract(gs)) * scale), 0, nativeSize - 1);
}

vec4 readTargetTexel(ivec2 uv, ivec2 logicalSize, ivec2 nativeSize, vec2 scale) {
    ivec2 p = ivec2(targetAxis(uv.x, logicalSize.x, targetShape.x, nativeSize.x, scale.x, wrapU),
                    targetAxis(uv.y, logicalSize.y, targetShape.y, nativeSize.y, scale.y, wrapV));
    if (any(lessThan(p, ivec2(0)))) return vec4(0);
    p.y = nativeSize.y - 1 - p.y;
    vec4 c = texelFetch(tex, p, 0);
    if (targetFormat.x >= 48) {
        int format = targetFormat.x & 15;
        if (format == 2 || format == 10) {
            uint z = uint(min(round(c.r * 65536.0), 65535.0));
            uint a = (z & 32768u) != 0u ? uint(targetFormat.z) :
                (targetFormat.w != 0 && (z & 32767u) == 0u ? 0u : uint(targetFormat.y));
            return vec4(uvec4((z & 31u) << 3, ((z >> 5) & 31u) << 3, ((z >> 10) & 31u) << 3, a)) / 255.0;
        }
        uint z = uint(min(round(c.r * 16777216.0), 16777215.0));
        uint a = uint(targetFormat.y);
        if (format == 0) {
            uint high = z >> 16;
            z <<= 8;
            a = high;
        } else if (targetFormat.w != 0 && z == 0u) {
            a = 0u;
        }
        return vec4(uvec4(z & 255u, (z >> 8) & 255u, (z >> 16) & 255u, a)) / 255.0;
    }
    if (targetFormat.x != 0) {
        bool set = targetFormat.x != 1 && c.a >= 128.0 / 255.0;
        bool clear = targetFormat.w != 0 && all(equal(c.rgb, vec3(0)));
        c.a = float(set ? targetFormat.z : clear ? 0 : targetFormat.y) / 255.0;
    }
    return c;
}
#endif

vec4 readTexel(ivec2 uv, ivec2 logicalSize, ivec2 nativeSize, vec2 scale) {
#ifndef GT3_UPLOADED_TEXTURE
    if (targetShape.x != 0)
        return readTargetTexel(uv, logicalSize, nativeSize, scale);
#endif
    ivec2 p = ivec2(wrap(uv.x, logicalSize.x, wrapU), wrap(uv.y, logicalSize.y, wrapV));
    return texelFetch(tex, p, 0);
}

vec4 sampleColor(vec2 pixel, int samplingFilter, ivec2 logicalSize, ivec2 nativeSize, vec2 scale) {
    if (samplingFilter == 0)
        return readTexel(ivec2(floor(pixel)), logicalSize, nativeSize, scale);
    vec2 uv = pixel - 0.5;
    ivec2 xy = ivec2(floor(uv));
    vec2 weight = fract(uv);
    return mix(mix(readTexel(xy, logicalSize, nativeSize, scale),
                   readTexel(xy + ivec2(1, 0), logicalSize, nativeSize, scale), weight.x),
               mix(readTexel(xy + ivec2(0, 1), logicalSize, nativeSize, scale),
                   readTexel(xy + 1, logicalSize, nativeSize, scale), weight.x), weight.y);
}

#ifndef GT3_UPLOADED_TEXTURE
int footprintTaps(float lx, float ly, int limit) {
    float minorLength = max(1.0, min(lx, ly));
    return int(min(float(limit), ceil(max(lx, ly) / minorLength)));
}
#endif

vec4 sampleGS() {
    ivec2 nativeSize = textureSize(tex, 0);
    int mag = tfx.w & 1, minification = (tfx.w >> 1) & 1;
#ifdef GT3_UPLOADED_TEXTURE
    ivec2 logicalSize = nativeSize;
    const vec2 scale = vec2(1);
    vec2 pixel = texel;
    const bool anisotropicMinification = false;
#else
    int anisotropy = tfx.w >> 2;
    if (targetShape.x < 0) {
        vec2 region = vec2(replacementRegion.zw);
        vec2 uv = (texel - vec2(replacementRegion.xy)) / region;
        vec2 dx = dFdx(texel) / region, dy = dFdy(texel) / region;
        vec4 centre = textureGrad(tex, uv, dx, dy);
        if (tfx.y != 0)
            centre.a = textureLod(tex, uv, 0.0).a * (128.0 / 255.0);
        if (anisotropy > 1) {
            float lx = length(dx * vec2(nativeSize)), ly = length(dy * vec2(nativeSize));
            int taps = footprintTaps(lx, ly, anisotropy);
            if (taps > 1) {
                vec2 stepUV = (lx >= ly ? dx : dy) / float(taps);
                vec2 crossUV = lx >= ly ? dy : dx;
                vec2 first = uv + stepUV * (0.5 - 0.5 * float(taps));
                vec4 sum = vec4(0);
                for (int i = 0; i < taps; ++i) {
                    vec4 tap = textureGrad(tex, first + float(i) * stepUV, stepUV, crossUV);
                    float weight = tfx.y != 0 ? tap.a : 1.0;
                    sum += vec4(tap.rgb * weight, weight);
                }
                if (sum.a > 0.0) centre.rgb = sum.rgb / sum.a;
            }
        }
        return centre;
    }
    ivec2 logicalSize = targetShape.x != 0 ? targetShape.zw : nativeSize;
    vec2 scale = targetShape.x != 0 ? vec2(nativeSize) / vec2(targetShape.xy) : vec2(1);
    vec2 pixel = texel * scale;
    bool anisotropicMinification = anisotropy > 1 && minification != 0;
#endif
    vec2 dx = vec2(0), dy = vec2(0);
    if (mag != minification || anisotropicMinification) {
        dx = dFdx(pixel);
        dy = dFdy(pixel);
    }
    float lx = dot(dx, dx), ly = dot(dy, dy);
    int filtering = max(lx, ly) > 1.0 ? minification : mag;
    vec4 centre = sampleColor(pixel, filtering, logicalSize, nativeSize, scale);
#ifndef GT3_UPLOADED_TEXTURE
    if (anisotropy <= 1 || filtering == 0 || max(lx, ly) <= 1.0)
        return centre;
    int taps = footprintTaps(sqrt(lx), sqrt(ly), anisotropy);
    if (taps <= 1)
        return centre;
    // Preserve the center alpha for GS tests/blends, and don't let fully
    // transparent taps contribute color to their visible neighbors.
    vec2 stepPx = (lx >= ly ? dx : dy) / float(taps);
    vec2 first = pixel + stepPx * (0.5 - 0.5 * float(taps));
    vec4 sum = vec4(0);
    for (int i = 0; i < taps; ++i) {
        vec4 tap = sampleColor(first + float(i) * stepPx, 1, logicalSize, nativeSize, scale);
        float weight = tfx.y != 0 ? tap.a : 1.0;
        sum += vec4(tap.rgb * weight, weight);
    }
    if (sum.a > 0.0) centre.rgb = sum.rgb / sum.a;
#endif
    return centre;
}

#ifndef GT3_NO_DISCARD
bool testAlpha(int a, int reference, int op) {
    if (op == 0) return false;
    if (op == 1) return true;
    if (op == 2) return a < reference;
    if (op == 3) return a <= reference;
    if (op == 4) return a == reference;
    if (op == 5) return a >= reference;
    if (op == 6) return a > reference;
    return a != reference;
}
#endif

ivec3 selectColor(int mode, ivec3 src, ivec3 dst) {
    return mode == 0 ? src : mode == 1 ? dst : ivec3(0);
}

void main() {
    vec2 fh = fogHide * gl_FragCoord.w;
    vec4 c = floor((gouraud ? color * gl_FragCoord.w : flatColor) * 255.0 + 0.5);
    if (tfx.x >= 0) {
        vec4 t = floor(sampleGS() * 255.0 + 0.5);
        vec3 rgb = tfx.x == 1 ? t.rgb : tfx.z != 0 ? floor(t.rgb * c.rgb / 255.0 + 0.5)
                                                        : floor(t.rgb * c.rgb / 128.0);
        if (tfx.x >= 2)
            rgb += c.a;
        float alpha = c.a;
        if (tfx.y != 0)
            alpha = tfx.x == 0 ? floor(t.a * c.a / 128.0) : tfx.x == 2 ? t.a + c.a : t.a;
        c = min(vec4(rgb, alpha), 255.0);
    }
#ifndef GT3_NO_DISCARD
    if (scanmask.x >= 2.0) {
        int row = int(floor((scanmask.z - gl_FragCoord.y) / scanmask.y));
        if ((row & 1) == (int(scanmask.x) & 1)) discard;
    }
    if (fh.y > 0.5 && fh.y < 1.5) discard;
    if (fh.y > 1.5 && c.a < 112.0) discard;
#endif
    if (fogColor.a != 0.0)
        c.rgb = floor(mix(fogColor.rgb, c.rgb, floor(clamp(fh.x, 0.0, 255.0)) / 255.0));
#ifndef GT3_NO_DISCARD
    if (alphaTest.x != 0) {
        bool passed = testAlpha(int(c.a), alphaTest.z, alphaTest.y);
        if (passed != (alphaTest.x == 1)) discard;
    }
#endif
#ifdef GT3_DESTINATION_READ
    ivec4 d = ivec4(0);
#ifdef GT3_NO_DISCARD
    const bool dateEnabled = false;
#else
    bool dateEnabled = destinationTest.x >= 0;
#endif
    if (blendFactor.x >= 0 || dateEnabled || destinationMask != 0u) {
#ifdef GT3_FRAMEBUFFER_FETCH
        d = ivec4(rgba * 255.0 + 0.5);
#else
        d = ivec4(texelFetch(destination, ivec2(gl_FragCoord.xy) - destinationOrigin, 0) * 255.0 + 0.5);
#endif
    }
#ifndef GT3_NO_DISCARD
    if (dateEnabled && (d.a >> 7) != destinationTest.x)
        discard;
#endif
    if (blendFactor.x >= 0 && (destinationTest.y == 0 || c.a >= 128.0)) {
        int factor = blendFactor.x == 0 ? int(c.a) :
                     blendFactor.x == 1 ? (blendFactor.z != 0 ? 128 : d.a) : blendFactor.y;
        ivec3 src = ivec3(c.rgb);
        ivec3 a = selectColor(blendEquation.x, src, d.rgb);
        ivec3 b = selectColor(blendEquation.y, src, d.rgb);
        ivec3 offset = selectColor(blendEquation.z, src, d.rgb);
        c.rgb = vec3(clamp((((a - b) * factor) >> 7) + offset, ivec3(0), ivec3(255)));
    }
#endif
    if (alphaTest.w != 0)
        c.a = float(int(c.a) | 128);
    if (frame16)
        c = vec4(ivec4(c) & ivec4(248, 248, 248, 128));
#ifdef GT3_DESTINATION_READ
    if (destinationMask != 0u) {
        ivec4 mask = ivec4((uvec4(destinationMask) >> uvec4(0u, 8u, 16u, 24u)) & 255u);
        c = vec4((ivec4(c) & ~mask) | (d & mask));
    }
#endif
    rgba = c * (1.0 / 255.0);
}
)";

constexpr const char *kEffectVertex = R"(#version 300 es
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";
constexpr const char *kEffectFragment = R"(#version 300 es
precision highp float;
precision highp int;
uniform highp sampler2D image;
uniform highp sampler2D curve;
uniform int mode;
uniform vec2 outputSize;
uniform ivec2 outputOrigin;
uniform vec3 channel[3];
uniform ivec4 box;
uniform ivec4 flare; // source width/height, then field/Cs for occlusion or tap counts for a copy
uniform vec4 wx[16], wy[16];
out vec4 rgba;

vec3 tone(int i) { return round(texelFetch(curve, ivec2(i, 0), 0).rgb * 255.0); }
vec4 corrected(ivec2 size) {
    ivec2 p = ivec2(gl_FragCoord.xy * vec2(size) / outputSize);
    ivec3 c = ivec3(round(texelFetch(image, p, 0).rgb * 255.0));
    vec3 rgb = floor(tone(c.r) * channel[0] / 128.0);
    rgb += floor(tone(c.b) * channel[2] / 128.0);
    rgb += floor(tone(c.g) * channel[1] / 128.0);
    return vec4(min(rgb, 255.0) / 255.0, 0.0);
}

vec4 occlusion(ivec2 size) {
    int fullHeight = flare.y * (flare.z != 0 ? 2 : 1);
    vec2 scale = vec2(size) / vec2(flare.xy);
    float covered = 0.0;
    for (int y = 0; y < box.w; ++y) {
        float weightY = wy[y >> 2][y & 3];
        if (weightY == 0.0) continue;
        int gy = clamp(box.y + y, 0, fullHeight - 1);
        if (flare.z != 0) gy /= 2;
        int row = size.y - 1 - int((float(gy) + 0.5) * scale.y);
        for (int x = 0; x < box.z; ++x) {
            float weightX = wx[x >> 2][x & 3];
            if (weightX == 0.0) continue;
            int gx = clamp(box.x + x, 0, flare.x - 1);
            int col = int((float(gx) + 0.5) * scale.x);
            covered += weightX * weightY * texelFetch(image, ivec2(col, row), 0).a;
        }
    }
    int a = int(round(clamp(covered, 0.0, 1.0) * 255.0));
    int c = min((flare.w * a) >> 7, 255);
    return vec4(ivec4(c, c, c, a)) / 255.0;
}

float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }
vec4 fxaa(ivec2 size) {
    vec2 pixel = 1.0 / vec2(size);
    vec2 uv = gl_FragCoord.xy * pixel;
    vec4 middle = texture(image, uv);
    float m = luma(middle.rgb);
    float n = luma(textureOffset(image, uv, ivec2(0, -1)).rgb);
    float s = luma(textureOffset(image, uv, ivec2(0, 1)).rgb);
    float w = luma(textureOffset(image, uv, ivec2(-1, 0)).rgb);
    float e = luma(textureOffset(image, uv, ivec2(1, 0)).rgb);
    float hi = max(m, max(max(n, s), max(w, e)));
    float lo = min(m, min(min(n, s), min(w, e)));
    float contrast = hi - lo;
    if (contrast < max(0.0625, hi * 0.125)) return middle;
    float nw = luma(textureOffset(image, uv, ivec2(-1, -1)).rgb);
    float ne = luma(textureOffset(image, uv, ivec2(1, -1)).rgb);
    float sw = luma(textureOffset(image, uv, ivec2(-1, 1)).rgb);
    float se = luma(textureOffset(image, uv, ivec2(1, 1)).rgb);
    float horizontal = 2.0*abs(n+s-2.0*m) + abs(ne+se-2.0*e) + abs(nw+sw-2.0*w);
    float vertical = 2.0*abs(w+e-2.0*m) + abs(nw+ne-2.0*n) + abs(sw+se-2.0*s);
    bool alongX = horizontal >= vertical;
    vec2 tangent = alongX ? vec2(pixel.x, 0) : vec2(0, pixel.y);
    vec2 normal = alongX ? vec2(0, pixel.y) : vec2(pixel.x, 0);
    float neg = alongX ? n : w, pos = alongX ? s : e;
    bool negative = abs(neg-m) >= abs(pos-m);
    float pairLuma = negative ? neg : pos;
    if (negative) normal = -normal;
    float edgeLuma = (pairLuma + m) * 0.5;
    float threshold = abs(pairLuma - m) * 0.25;
    vec2 edge = uv + normal * 0.5;
    float d0 = 1.0, d1 = 1.0;
    float a = luma(texture(image, edge - tangent).rgb) - edgeLuma;
    float b = luma(texture(image, edge + tangent).rgb) - edgeLuma;
    const float distances[7] = float[7](1.5, 2.0, 2.0, 2.0, 2.0, 4.0, 8.0);
    for (int i = 0; i < 7; ++i) {
        if (abs(a) >= threshold && abs(b) >= threshold) break;
        if (abs(a) < threshold) {
            d0 += distances[i];
            a = luma(texture(image, edge - tangent*d0).rgb) - edgeLuma;
        }
        if (abs(b) < threshold) {
            d1 += distances[i];
            b = luma(texture(image, edge + tangent*d1).rgb) - edgeLuma;
        }
    }
    bool valid = ((d0 < d1 ? a : b) < 0.0) != (m < edgeLuma);
    float span = valid ? 0.5 - min(d0, d1) / (d0 + d1) : 0.0;
    float subpixel = clamp(abs((2.0*(n+s+w+e) + nw+ne+sw+se) / 12.0 - m) / contrast, 0.0, 1.0);
    subpixel = subpixel * subpixel * (3.0 - 2.0 * subpixel);
    return vec4(texture(image, uv + normal * max(span, subpixel*subpixel*0.5)).rgb, middle.a);
}

void main() {
    ivec2 size = textureSize(image, 0);
    if (mode == 0) rgba = corrected(size);
    else if (mode == 1) rgba = fxaa(size);
    else if (mode == 2) rgba = occlusion(size);
    else {
        vec2 footprint = vec2(box.zw) / (outputSize * vec2(flare.xy));
        vec2 origin = vec2(box.xy) / vec2(flare.xy);
        vec2 pixel = gl_FragCoord.xy - vec2(outputOrigin);
        ivec2 taps = flare.zw;
        if (all(equal(taps, ivec2(1)))) {
            rgba = textureLod(image, origin + pixel * footprint, 0.0);
        } else {
            vec2 stepSize = footprint / vec2(taps);
            vec2 first = origin + (pixel - 0.5) * footprint + 0.5 * stepSize;
            vec4 sum = vec4(0);
            for (int y = 0; y < taps.y; ++y)
                for (int x = 0; x < taps.x; ++x)
                    sum += textureLod(image, first + vec2(x, y) * stepSize, 0.0);
            rgba = sum / float(taps.x * taps.y);
        }
    }
}
)";

GLuint compile(GLenum type, const char *source, const char *preamble = nullptr)
{
    GLuint shader = glCreateShader(type);
    if (!shader)
        return 0;
    const char *sources[] = {preamble, source};
    glShaderSource(shader, preamble ? 2 : 1, preamble ? sources : sources + 1, nullptr);
    glCompileShader(shader);
    GLint ok;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok)
        return shader;
    char message[1024]{};
    glGetShaderInfoLog(shader, sizeof(message), nullptr, message);
    pclog::write("GLES sprites: %s", message);
    glDeleteShader(shader);
    return 0;
}


GLuint link(GLuint vs, GLuint fs)
{
    GLuint program = 0;
    if (vs && fs) {
        program = glCreateProgram();
        if (program) {
            glAttachShader(program, vs);
            glAttachShader(program, fs);
            glLinkProgram(program);
            GLint linked = GL_FALSE;
            glGetProgramiv(program, GL_LINK_STATUS, &linked);
            if (!linked) {
                char message[1024]{};
                glGetProgramInfoLog(program, sizeof(message), nullptr, message);
                pclog::write("GLES: %s", message);
                glDeleteProgram(program);
                program = 0;
            }
        }
    }
    glDeleteShader(vs);
    glDeleteShader(fs);
    return program;
}

bool has_extension(const char *wanted)
{
    GLint n = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &n);
    for (GLint i = 0; i < n; ++i) {
        const auto *extension = reinterpret_cast<const char *>(glGetStringi(GL_EXTENSIONS, i));
        if (extension && std::strcmp(extension, wanted) == 0)
            return true;
    }
    return false;
}

bool debug_enabled(const char *name)
{
    char value[PROP_VALUE_MAX]{};
    return __system_property_get(name, value) == 0 || std::strcmp(value, "0") != 0;
}
} // namespace

GlesSprites::ModelGeometry::~ModelGeometry()
{
    reset();
}

GlesSprites::ModelGeometry::ModelGeometry(ModelGeometry &&other) noexcept
    : owner_(std::exchange(other.owner_, nullptr)), slot_(std::exchange(other.slot_, 0))
{
}

GlesSprites::ModelGeometry &GlesSprites::ModelGeometry::operator=(ModelGeometry &&other) noexcept
{
    if (this != &other) {
        reset();
        owner_ = std::exchange(other.owner_, nullptr);
        slot_ = std::exchange(other.slot_, 0);
    }
    return *this;
}

void GlesSprites::ModelGeometry::reset() noexcept
{
    if (owner_) {
        owner_->retire_model_geometry(slot_);
        owner_ = nullptr;
        slot_ = 0;
    }
}

void GlesSprites::ModelPage::recycle(ModelRange range)
{
    const auto next = std::lower_bound(free.begin(), free.end(), range.begin,
        [](const ModelRange &r, std::size_t begin) { return r.begin < begin; });
    const bool joinsNext = next != free.end() && range.end == next->begin;
    if (next != free.begin() && (next - 1)->end == range.begin) {
        (next - 1)->end = joinsNext ? next->end : range.end;
        if (joinsNext)
            free.erase(next);
    } else if (joinsNext) {
        next->begin = range.begin;
    } else {
        free.insert(next, range);
    }
}

bool GlesSprites::init_model_page(ModelPage &page, std::size_t bytes)
{
    glGenVertexArrays(1, &page.vao);
    glGenBuffers(1, &page.buffer);
    if (page.vao && page.buffer) {
        bind_vertex_array(page.vao);
        // GLES allows one store to serve as both VBO and IBO. Each mesh
        // then needs one contiguous free range rather than two matching holes.
        glBindBuffer(GL_ARRAY_BUFFER, page.buffer);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(bytes), nullptr, GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, page.buffer);
        using V = gt3vif::Vertex;
        const auto attr = [](GLuint slot, GLint size, GLenum type, std::size_t offset) {
            glVertexAttribPointer(slot, size, type, GL_FALSE, sizeof(V), reinterpret_cast<const void *>(offset));
            glEnableVertexAttribArray(slot);
        };
        attr(0, 3, GL_FLOAT, offsetof(V, pos));
        attr(1, 3, GL_FLOAT, offsetof(V, pos2));
        attr(2, 3, GL_FLOAT, offsetof(V, nrm));
        attr(3, 3, GL_FLOAT, offsetof(V, nrm2));
        attr(4, 2, GL_FLOAT, offsetof(V, st));
        attr(5, 2, GL_FLOAT, offsetof(V, st2));
        attr(6, 4, GL_UNSIGNED_BYTE, offsetof(V, rgba));
        attr(7, 4, GL_UNSIGNED_BYTE, offsetof(V, rgba2));
        // The model shader only consumes the secondary fields in their morph formats.
    }
    const auto error = glGetError();
    if (error != GL_NO_ERROR || !page.vao || !page.buffer) {
        pclog::write("GLES: resident model page setup failed (0x%04X)", static_cast<unsigned>(error));
        release_model_page(page);
        return false;
    }
    page.capacity = bytes;
    page.free.push_back({0, bytes});
    modelPageBytes_ += bytes;
    return true;
}

void GlesSprites::release_model_page(ModelPage &page)
{
    // GL retains the deleted objects as needed for already submitted draws.
    if (page.vao) {
        glDeleteVertexArrays(1, &page.vao);
        if (activeVao_ == page.vao)
            activeVao_ = 0;
    }
    if (page.buffer)
        glDeleteBuffers(1, &page.buffer);
    modelPageBytes_ -= page.capacity;
    page = {};
}

void GlesSprites::retire_model_geometry(std::size_t slot)
{
    // Model load/write notifications may run without the EGL context.
    modelAllocations_[slot - 1].next = retiredModelAllocations_;
    retiredModelAllocations_ = slot;
}

void GlesSprites::release_retired_models()
{
    while (retiredModelAllocations_) {
        const auto slot = retiredModelAllocations_;
        auto &allocation = modelAllocations_[slot - 1];
        retiredModelAllocations_ = allocation.next;
        auto &page = modelPages_[allocation.page];
        if (--page.live == 0)
            release_model_page(page);
        else
            page.recycle(allocation.range);
        allocation.next = freeModelAllocations_;
        freeModelAllocations_ = slot;
    }
}

GlesSprites::~GlesSprites()
{
    glDeleteBuffers(1, &buffer_);
    glDeleteBuffers(1, &indexBuffer_);
    glDeleteVertexArrays(1, &vao_);
    if (triangleVao_)
        glDeleteVertexArrays(1, &triangleVao_);
    if (destination_)
        glDeleteTextures(1, &destination_);
    if (curve_)
        glDeleteTextures(1, &curve_);
    if (effect_)
        glDeleteProgram(effect_);
    glDeleteProgram(plain_.id);
    glDeleteProgram(destinationRead_.id);
    glDeleteProgram(modelPlain_.pipe.id);
    glDeleteProgram(modelDestinationRead_.pipe.id);
    glDeleteProgram(modelFetchNoDiscard_.pipe.id);
    for (auto &variants : modelUploaded_)
        for (auto &program : variants)
            glDeleteProgram(program.pipe.id);
    for (auto &page : modelPages_)
        release_model_page(page);
}

bool GlesSprites::init()
{
    release_retired_models();
    if (plain_.id)
        return true;
    const auto program = link(compile(GL_VERTEX_SHADER, kVertex), compile(GL_FRAGMENT_SHADER, kFragment, kBase));
    if (!program)
        return false;
    GLuint destination = 0;
    if (has_extension("GL_EXT_shader_framebuffer_fetch")) {
        destination = link(compile(GL_VERTEX_SHADER, kVertex), compile(GL_FRAGMENT_SHADER, kFragment, kFetch));
        framebufferFetch_ = destination != 0;
    }
    if (!destination)
        destination = link(compile(GL_VERTEX_SHADER, kVertex), compile(GL_FRAGMENT_SHADER, kFragment, kCopy));
    if (!destination) {
        glDeleteProgram(program);
        return false;
    }

    using pgl::prim::GsVertex;
    // Upload the recorder's vertex pairs directly. Each GPU instance reads
    // two fixed-point coordinates and the kicking vertex's flat colour.
    constexpr GLsizei stride = 2 * sizeof(GsVertex);
    static_assert(offsetof(GsVertex, y) == offsetof(GsVertex, x) + sizeof(uint16_t));
    static_assert(offsetof(GsVertex, v) == offsetof(GsVertex, u) + sizeof(uint16_t));
    glGenVertexArrays(1, &vao_);
    glGenBuffers(1, &buffer_);
    bind_vertex_array(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, buffer_);
    glVertexAttribIPointer(0, 2, GL_UNSIGNED_SHORT, stride, reinterpret_cast<const void *>(offsetof(GsVertex, x)));
    glVertexAttribIPointer(1, 2, GL_UNSIGNED_SHORT, stride,
                           reinterpret_cast<const void *>(sizeof(GsVertex) + offsetof(GsVertex, x)));
    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride,
                          reinterpret_cast<const void *>(sizeof(GsVertex) + offsetof(GsVertex, rgba)));
    glVertexAttribIPointer(3, 2, GL_UNSIGNED_SHORT, stride, reinterpret_cast<const void *>(offsetof(GsVertex, u)));
    glVertexAttribIPointer(4, 2, GL_UNSIGNED_SHORT, stride,
                           reinterpret_cast<const void *>(sizeof(GsVertex) + offsetof(GsVertex, u)));
    glVertexAttribIPointer(5, 1, GL_UNSIGNED_INT, stride,
                           reinterpret_cast<const void *>(sizeof(GsVertex) + offsetof(GsVertex, z)));
    for (GLuint i = 0; i < 6; ++i) {
        glEnableVertexAttribArray(i);
        glVertexAttribDivisor(i, 1);
    }
    glGenVertexArrays(1, &triangleVao_);
    bind_vertex_array(triangleVao_);
    glBindBuffer(GL_ARRAY_BUFFER, buffer_);
    glGenBuffers(1, &indexBuffer_);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indexBuffer_);
    glVertexAttribPointer(6, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<const void *>(offsetof(Vertex, xyzw)));
    glVertexAttribPointer(7, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<const void *>(offsetof(Vertex, st)));
    glVertexAttribPointer(8, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex), reinterpret_cast<const void *>(offsetof(Vertex, rgba)));
    glVertexAttribPointer(9, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<const void *>(offsetof(Vertex, fog)));
    for (GLuint i = 6; i <= 9; ++i)
        glEnableVertexAttribArray(i);
    GLenum error = glGetError();
    if (error != GL_NO_ERROR) {
        pclog::write("GLES sprites: vertex stream setup failed (0x%04X)", error);
        glDeleteBuffers(1, &buffer_);
        glDeleteBuffers(1, &indexBuffer_);
        glDeleteVertexArrays(1, &vao_);
        glDeleteVertexArrays(1, &triangleVao_);
        glDeleteProgram(program);
        glDeleteProgram(destination);
        buffer_ = indexBuffer_ = vao_ = triangleVao_ = activeVao_ = 0;
        return false;
    }
    init_program(plain_, program);
    init_program(destinationRead_, destination);
    pclog::write("GLES: destination reads use %s", framebufferFetch_ ? "coherent framebuffer fetch" : "texture snapshots");
    return true;
}

void GlesSprites::init_program(Program &p, GLuint id)
{
    p.id = id;
    p.transform = glGetUniformLocation(id, "gsTransform");
    p.pixelCenter = glGetUniformLocation(id, "gsPixelCenter");
    p.designScale = glGetUniformLocation(id, "gsDesignScale");
    p.textureMode.location = glGetUniformLocation(id, "tfx");
    p.clampU.location = glGetUniformLocation(id, "wrapU");
    p.clampV.location = glGetUniformLocation(id, "wrapV");
    p.depthScale = glGetUniformLocation(id, "gsDepth");
    p.targetShape.location = glGetUniformLocation(id, "targetShape");
    p.replacementRegion.location = glGetUniformLocation(id, "replacementRegion");
    p.targetFormat.location = glGetUniformLocation(id, "targetFormat");
    p.frame16.location = glGetUniformLocation(id, "frame16");
    p.scanmask.location = glGetUniformLocation(id, "scanmask");
    p.destinationTest.location = glGetUniformLocation(id, "destinationTest");
    p.destinationMask.location = glGetUniformLocation(id, "destinationMask");
    p.alphaTest.location = glGetUniformLocation(id, "alphaTest");
    p.blendEquation.location = glGetUniformLocation(id, "blendEquation");
    p.blendFactor.location = glGetUniformLocation(id, "blendFactor");
    p.destinationOrigin.location = glGetUniformLocation(id, "destinationOrigin");
    p.projected.location = glGetUniformLocation(id, "projected");
    p.gouraud.location = glGetUniformLocation(id, "gouraud");
    p.fogColor.location = glGetUniformLocation(id, "fogColor");
    p.flarePixel = glGetUniformLocation(id, "flarePixel");
    bind_program(id);
    glUniform1i(glGetUniformLocation(id, "destination"), 1);
    glUniform1i(glGetUniformLocation(id, "flareStrip"), 2);
    glUniform2i(p.flarePixel, 0, -1);
}

bool GlesSprites::init_model_programs()
{
    if (modelProgramAttempted_)
        return modelPlain_.pipe.id != 0;
    modelProgramAttempted_ = true;
    const auto plain = link(compile(GL_VERTEX_SHADER, kModelVertex), compile(GL_FRAGMENT_SHADER, kFragment, kBase));
    if (!plain)
        return false;
    const auto destination = link(compile(GL_VERTEX_SHADER, kModelVertex),
                                  compile(GL_FRAGMENT_SHADER, kFragment, framebufferFetch_ ? kFetch : kCopy));
    if (!destination) {
        glDeleteProgram(plain);
        return false;
    }
    init_model_program(modelPlain_, plain);
    init_model_program(modelDestinationRead_, destination);
    return true;
}

GlesSprites::ModelProgram &GlesSprites::use_model_program(const Texture *texture, const Alpha &alpha,
                                                         const Blend *blend, const ModelDraw &model)
{
    // Keep early depth rejection available when the GS cannot discard.
    bool noDiscard = alpha.gate == pgl::gs::AlphaGate::None && alpha.scanmask < 2 &&
                     model.part.hideOn == 0.0f;
    const bool fetch = blend && framebufferFetch_;
    bool specializeUploaded = !blend || fetch;
    if (fetch) {
        static const bool fetchUploaded = debug_enabled("debug.gt3.fetch_uploaded");
        specializeUploaded = fetchUploaded;
        if (noDiscard && blend->date < 0) {
            static const bool fetchEarlyDepth = debug_enabled("debug.gt3.fetch_early_depth");
            noDiscard = fetchEarlyDepth;
        } else {
            noDiscard = false;
        }
    }

    if (specializeUploaded && texture && texture->id && texture->sourceW == 0 &&
        texture->replacement.w == 0 && texture->anisotropy <= 1) {
        auto &program = modelUploaded_[fetch][noDiscard];
        auto &attempted = modelUploadedAttempted_[fetch][noDiscard];
        if (!attempted) {
            attempted = true;
            constexpr const char *preambles[2][2] = {
                {kUploaded, kUploadedNoDiscard},
                {kFetchUploaded, kFetchUploadedNoDiscard},
            };
            const auto id = link(compile(GL_VERTEX_SHADER, kModelVertex),
                                 compile(GL_FRAGMENT_SHADER, kFragment, preambles[fetch][noDiscard]));
            if (id)
                init_model_program(program, id);
        }
        if (program.pipe.id)
            return program;
    }

    if (fetch && noDiscard) {
        if (!modelFetchNoDiscardAttempted_) {
            modelFetchNoDiscardAttempted_ = true;
            const auto id = link(compile(GL_VERTEX_SHADER, kModelVertex),
                                 compile(GL_FRAGMENT_SHADER, kFragment, kFetchNoDiscard));
            if (id)
                init_model_program(modelFetchNoDiscard_, id);
        }
        if (modelFetchNoDiscard_.pipe.id)
            return modelFetchNoDiscard_;
    }
    return blend ? modelDestinationRead_ : modelPlain_;
}

void GlesSprites::init_model_program(ModelProgram &p, GLuint id)
{
    init_program(p.pipe, id);
    p.matrix = glGetUniformLocation(id, "modelMatrix");
    p.params = glGetUniformLocation(id, "modelParams[0]");
    p.mode.location = glGetUniformLocation(id, "modelMode");
    p.lighting = glGetUniformLocation(id, "modelLight[0]");
}

void GlesSprites::model_state(ModelProgram &p, const ModelDraw &model, bool fog)
{
    const auto &vu = model.vu;
    const auto &view = model.view;
    const auto &part = model.part;
    const float sx = 2.0f * vu.viewScale[0] / view.gsWidth;
    const float sy = -2.0f * vu.viewScale[1] / view.gsHeight;
    const float cx = 2.0f * (vu.viewCenter[0] - view.offsetX * (1.0f / 16) +
                             0.5f * view.gsWidth / view.pixelWidth) / view.gsWidth - 1.0f;
    const float cy = 1.0f - 2.0f * (vu.viewCenter[1] - view.offsetY * (1.0f / 16) +
                                       0.4375f * view.gsHeight / view.pixelHeight) / view.gsHeight;
    const float sz = 2.0f * pgl::prim::depthOf(1, view.zPsm);
    const float params[6][4] = {
        {sx, sy, cx, cy},
        {vu.viewScale[2], vu.viewCenter[2] + model.overlay, sz, vu.projZ[2]},
        {vu.projZ[0], vu.projZ[1], vu.viewCenter[3], vu.viewScale[3]},
        {model.texW, model.texH, vu.limits[3], 0},
        {part.hideC[0], part.hideC[1], part.hideC[2], part.hideOn},
        {part.hideH[0], part.hideH[1], part.hideH[2], part.morphWeight},
    };
    if (replace_uniform_data(p.matrixValue, vu.m, sizeof(vu.m)))
        glUniformMatrix4fv(p.matrix, 1, GL_FALSE, vu.m);
    if (replace_uniform_data(p.paramsValue, params[0], sizeof(params)))
        glUniform4fv(p.params, 6, params[0]);
    p.mode.set<glUniform4i>(model.light, model.exponent, model.format, fog);
    GLsizei lightVectors = 0;
    switch (model.light) {
    case ModelLight::Unlit: break;
    case ModelLight::Diffuse:
    case ModelLight::Spec2: lightVectors = 9; break;
    case ModelLight::Spec4: lightVectors = 16; break;
    case ModelLight::Constant: lightVectors = 3; break;
    case ModelLight::Local: lightVectors = 5; break;
    case ModelLight::EnvSphere:
    case ModelLight::EnvPanorama: lightVectors = 6; break;
    }
    if (lightVectors && replace_uniform_data(p.lightingValue, part.light[0], lightVectors * sizeof(part.light[0])))
        glUniform4fv(p.lighting, lightVectors, part.light[0]);
}

void GlesSprites::bind_program(GLuint id)
{
    if (activeProgram_ != id) {
        glUseProgram(id);
        activeProgram_ = id;
    }
}

void GlesSprites::bind_vertex_array(GLuint id)
{
    if (activeVao_ != id) {
        glBindVertexArray(id);
        activeVao_ = id;
    }
}

GlesSprites::Program &GlesSprites::use_program(const Blend *blend)
{
    auto &p = blend ? destinationRead_ : plain_;
    bind_program(p.id);
    return p;
}

void GlesSprites::capture(int left, int bottom, int width, int height)
{
    glActiveTexture(GL_TEXTURE1);
    if (!destination_) {
        glGenTextures(1, &destination_);
        glBindTexture(GL_TEXTURE_2D, destination_);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    } else {
        glBindTexture(GL_TEXTURE_2D, destination_);
    }
    if (width > destinationW_ || height > destinationH_) {
        destinationW_ = std::max(destinationW_, width);
        destinationH_ = std::max(destinationH_, height);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, destinationW_, destinationH_, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    }
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, left, bottom, width, height);
    glActiveTexture(GL_TEXTURE0);
}

void GlesSprites::draw(const pgl::prim::GsVertex *pairs, GLsizei spriteCount, const View &view,
                       const Texture *texture, const Alpha *alpha, const Blend *blend)
{
    auto &p = use_program(blend);
    glUniform4f(p.transform, static_cast<float>(view.offsetX), static_cast<float>(view.offsetY),
                2.0f / view.gsWidth, -2.0f / view.gsHeight);
    // GLES's lower-left origin reverses the horizontal-edge tie from D3D.
    // Bias the y edge in by one GLES subpixel so integer GS rows start at
    // their leading edge and end before the next sprite's first sample.
    glUniform2f(p.pixelCenter, 0.5f * view.gsWidth / view.pixelWidth,
                (0.5f - 1.0f / 16.0f) * view.gsHeight / view.pixelHeight);
    glUniform2f(p.designScale, view.designX, view.designY);
    glUniform2f(p.depthScale, pgl::prim::depthOf(1, view.zPsm), pgl::prim::depthOf(UINT32_MAX, view.zPsm));
    p.projected.set<glUniform1i>(false);
    p.gouraud.set<glUniform1i>(false);
    p.fogColor.set<glUniform4f>(0, 0, 0, 0);
    fragment_state(p, texture, alpha, blend);
    bind_vertex_array(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, buffer_);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(spriteCount) * 2 * sizeof(*pairs), pairs, GL_STREAM_DRAW);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, spriteCount);
}

void GlesSprites::load_triangles(const Vertex *vertices, GLsizei count, const uint32_t *indices, GLsizei indexCount)
{
    glBindBuffer(GL_ARRAY_BUFFER, buffer_);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(count) * sizeof(*vertices), vertices, GL_STREAM_DRAW);
    if (indexCount) {
        bind_vertex_array(triangleVao_);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(indexCount) * sizeof(*indices), indices, GL_STREAM_DRAW);
    }
}

bool GlesSprites::load_model_geometry(ModelGeometry &geometry, const gt3vif::Mesh &mesh)
{
    if (geometry)
        return geometry.owner_ == this;
    if (mesh.vertices.empty() || mesh.indices.empty() || !plain_.id || !init_model_programs())
        return false;

    release_retired_models();
    constexpr std::size_t stride = sizeof(gt3vif::Vertex);
    if (mesh.vertices.size() > kMaxResidentModelBytes / stride)
        return false;
    const auto vertexBytes = mesh.vertices.size() * stride;
    if (mesh.indices.size() > (kMaxResidentModelBytes - vertexBytes) / sizeof(uint32_t))
        return false;
    const auto indexBytes = mesh.indices.size() * sizeof(uint32_t);
    const auto bytes = vertexBytes + indexBytes;

    // Align the vertex base to the static VAO's stride. Charge the leading
    // padding to this allocation so retiring it restores the entire range.
    const auto align_vertex = [](std::size_t offset) { return (offset + stride - 1) / stride * stride; };
    ModelPage *page = nullptr, *unused = nullptr;
    std::vector<ModelRange>::iterator range;
    for (auto &candidate : modelPages_) {
        if (!candidate.capacity) {
            if (!unused)
                unused = &candidate;
            continue;
        }
        const auto fit = std::find_if(candidate.free.begin(), candidate.free.end(), [&](const ModelRange &r) {
            return align_vertex(r.begin) + bytes <= r.end;
        });
        if (fit != candidate.free.end()) {
            page = &candidate;
            range = fit;
            break;
        }
    }
    if (!page) {
        const auto available = kMaxResidentModelBytes - modelPageBytes_;
        if (!unused || bytes > available ||
            !init_model_page(*unused, std::max(bytes, std::min(kModelPageBytes, available))))
            return false;
        page = unused;
        range = page->free.begin();
    }

    const auto vertexOffset = align_vertex(range->begin);
    const auto indexOffset = vertexOffset + vertexBytes;
    const auto baseVertex = static_cast<uint32_t>(vertexOffset / stride);
    const auto *indices = mesh.indices.data();
    if (baseVertex || std::any_of(mesh.batches.begin(), mesh.batches.end(), [](const gt3vif::Batch &batch) {
        return batch.indexCount && batch.firstVertex;
    })) {
        // VIF batches append contiguous index spans in packet order. Add the
        // batch and page vertex bases without touching the provoking vertex.
        modelIndices_.clear();
        modelIndices_.reserve(mesh.indices.size());
        for (const auto &batch : mesh.batches)
            for (uint32_t i = 0; i < batch.indexCount; ++i)
                modelIndices_.push_back(indices[batch.firstIndex + i] + batch.firstVertex + baseVertex);
        indices = modelIndices_.data();
    }

    // SubData is a synchronized GL update, unlike an UNSYNCHRONIZED map:
    // an earlier draw may still be reading a retired and now reused range.
    glBindBuffer(GL_ARRAY_BUFFER, page->buffer);
    glBufferSubData(GL_ARRAY_BUFFER, static_cast<GLintptr>(vertexOffset),
                    static_cast<GLsizeiptr>(vertexBytes), mesh.vertices.data());
    glBufferSubData(GL_ARRAY_BUFFER, static_cast<GLintptr>(indexOffset),
                    static_cast<GLsizeiptr>(indexBytes), indices);
    const auto error = glGetError();
    if (error != GL_NO_ERROR) {
        pclog::write("GLES: resident model upload failed (0x%04X)", static_cast<unsigned>(error));
        if (!page->live)
            release_model_page(*page);
        return false;
    }

    const auto end = indexOffset + indexBytes;
    const ModelAllocation allocation{{range->begin, end}, static_cast<std::size_t>(page - modelPages_.data()),
                                     indexOffset};
    if (freeModelAllocations_) {
        geometry.slot_ = freeModelAllocations_;
        auto &slot = modelAllocations_[freeModelAllocations_ - 1];
        freeModelAllocations_ = slot.next;
        slot = allocation;
    } else {
        modelAllocations_.push_back(allocation);
        geometry.slot_ = modelAllocations_.size();
    }
    if (end == range->end)
        page->free.erase(range);
    else
        range->begin = end;
    ++page->live;
    geometry.owner_ = this;
    return true;
}

void GlesSprites::draw_triangles(GLenum mode, GLint first, GLsizei count, bool gouraud, const Texture *texture,
                                 const Alpha &alpha, const Blend *blend, bool indexed, const pgl::gs::FogCol *fog,
                                 const FlareSample *flare, const ModelDraw *model)
{
    auto *modelProgram = model ? &use_model_program(texture, alpha, blend, *model) : nullptr;
    auto &p = modelProgram ? modelProgram->pipe : use_program(blend);
    if (modelProgram) {
        bind_program(p.id);
        model_state(*modelProgram, *model, fog != nullptr);
    } else {
        if (flare) {
            glActiveTexture(GL_TEXTURE2);
            glBindTexture(GL_TEXTURE_2D, flare->texture);
            glActiveTexture(GL_TEXTURE0);
            glUniform2i(p.flarePixel, flare->x, flare->y);
            p.flareActive = true;
        } else if (p.flareActive) {
            glUniform2i(p.flarePixel, 0, -1);
            p.flareActive = false;
        }
        p.projected.set<glUniform1i>(true);
    }
    p.gouraud.set<glUniform1i>(gouraud);
    if (fog)
        p.fogColor.set<glUniform4f>(fog->r, fog->g, fog->b, 1);
    else
        p.fogColor.set<glUniform4f>(0, 0, 0, 0);
    fragment_state(p, texture, &alpha, blend);
    std::size_t indexOffset = 0;
    if (model) {
        const auto &allocation = modelAllocations_[model->geometry.slot_ - 1];
        bind_vertex_array(modelPages_[allocation.page].vao);
        indexOffset = allocation.indexOffset;
    } else {
        bind_vertex_array(triangleVao_);
    }
    if (model || indexed)
        glDrawElements(mode, count, GL_UNSIGNED_INT,
                       reinterpret_cast<const void *>(indexOffset + static_cast<std::size_t>(first) * sizeof(uint32_t)));
    else
        glDrawArrays(mode, first, count);
}

void GlesSprites::fragment_state(Program &p, const Texture *texture, const Alpha *alpha, const Blend *blend)
{
    if (alpha && alpha->gate != pgl::gs::AlphaGate::None)
        p.alphaTest.set<glUniform4i>(alpha->gate, alpha->compare, alpha->reference, alpha->forceHighBit);
    else
        p.alphaTest.set<glUniform4i>(0, 0, 0, alpha && alpha->forceHighBit);
    p.frame16.set<glUniform1i>(alpha && alpha->frame16);
    if (alpha && alpha->scanmask >= 2)
        p.scanmask.set<glUniform3f>(alpha->scanmask, alpha->rowScale, alpha->targetHeight);
    else
        p.scanmask.set<glUniform3f>(0, 0, 0);
    if (blend) {
        const auto &b = blend->equation;
        p.blendEquation.set<glUniform3i>(b.a, b.b, b.d);
        p.blendFactor.set<glUniform3i>(blend->enabled ? b.c : -1, b.fix, blend->opaqueDestination);
        p.destinationOrigin.set<glUniform2i>(blend->left, blend->bottom);
        p.destinationTest.set<glUniform2i>(blend->date, blend->pabe);
        p.destinationMask.set<glUniform1ui>(blend->fbmask);
    }
    if (texture) {
        // The renderer restores unit zero after flare, feedback and post effects.
        glBindTexture(GL_TEXTURE_2D, texture->id);
        const int minFilter = texture->minFilter >= 0 ? texture->minFilter : texture->linear;
        p.textureMode.set<glUniform4i>(texture->function, texture->useAlpha, texture->fullColor,
                                      texture->linear | (minFilter << 1) | (texture->anisotropy << 2));
        const auto &clamp = texture->clamp;
        p.clampU.set<glUniform3i>(clamp.wms, clamp.minu, clamp.maxu);
        p.clampV.set<glUniform3i>(clamp.wmt, clamp.minv, clamp.maxv);
        const auto &r = texture->replacement;
        if (r.w) {
            p.targetShape.set<glUniform4i>(-1, 0, 0, 0);
            p.replacementRegion.set<glUniform4i>(r.x, r.y, r.w, r.h);
            const bool wrapS = (clamp.wms == 0 || clamp.wms == 3) && r.x == 0 && int(r.w) >= texture->texW;
            const bool wrapT = (clamp.wmt == 0 || clamp.wmt == 3) && r.y == 0 && int(r.h) >= texture->texH;
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrapS ? GL_REPEAT : GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrapT ? GL_REPEAT : GL_CLAMP_TO_EDGE);
        } else {
            p.targetShape.set<glUniform4i>(texture->sourceW, texture->sourceH, texture->texW, texture->texH);
        }
        const auto &a = texture->texa;
        if (texture->sourceW)
            p.targetFormat.set<glUniform4i>(texture->psm, a.ta0, a.ta1, a.aem);
    } else {
        p.textureMode.set<glUniform4i>(-1, 0, 0, 0);
    }
}

bool GlesSprites::begin_effect(GLuint source, int mode)
{
    if (!effect_) {
        effect_ = link(compile(GL_VERTEX_SHADER, kEffectVertex), compile(GL_FRAGMENT_SHADER, kEffectFragment));
        if (!effect_)
            return false;
        bind_program(effect_);
        glUniform1i(glGetUniformLocation(effect_, "curve"), 1);
        effectMode_ = glGetUniformLocation(effect_, "mode");
        effectSize_ = glGetUniformLocation(effect_, "outputSize");
        effectOrigin_ = glGetUniformLocation(effect_, "outputOrigin");
        effectMatrix_ = glGetUniformLocation(effect_, "channel[0]");
        effectBox_ = glGetUniformLocation(effect_, "box");
        effectFlare_ = glGetUniformLocation(effect_, "flare");
        effectWeightsX_ = glGetUniformLocation(effect_, "wx[0]");
        effectWeightsY_ = glGetUniformLocation(effect_, "wy[0]");
    } else {
        bind_program(effect_);
    }
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDepthMask(GL_FALSE);
    bind_vertex_array(triangleVao_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, source);
    glUniform1i(effectMode_, mode);
    return true;
}

bool GlesSprites::color_correct(GLuint source, int width, int height, const pglr::CmdPfxColor &cmd)
{
    if (!begin_effect(source, 0))
        return false;
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    glUniform2f(effectSize_, width, height);
    const uint32_t columns[]{cmd.colR, cmd.colG, cmd.colB};
    float matrix[9];
    for (int j = 0; j < 3; ++j)
        for (int i = 0; i < 3; ++i)
            matrix[j*3+i] = (columns[j] >> (i*8)) & 255;
    glUniform3fv(effectMatrix_, 3, matrix);
    glActiveTexture(GL_TEXTURE1);
    if (!curve_) {
        glGenTextures(1, &curve_);
        glBindTexture(GL_TEXTURE_2D, curve_);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGB8, 256, 1);
    } else {
        glBindTexture(GL_TEXTURE_2D, curve_);
    }
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 1, GL_RGB, GL_UNSIGNED_BYTE, cmd.curve);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glActiveTexture(GL_TEXTURE0);
    return true;
}

bool GlesSprites::antialias(GLuint source)
{
    if (!begin_effect(source, 1))
        return false;
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    return true;
}

bool GlesSprites::flare_result(GLuint source, const PglrFlareQuery &query, int sourceHeight,
                              const float *wx, const float *wy)
{
    if (!begin_effect(source, 2))
        return false;
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glViewport(query.q & 63, query.resultH - 1 - (query.q >> 6), 1, 1);
    glUniform4i(effectBox_, query.box[0], query.box[1],
                std::clamp(query.box[2] + 1, 1, 64), std::clamp(query.box[3] + 1, 1, 64));
    glUniform4i(effectFlare_, query.frameW, sourceHeight, query.halfY, query.cs);
    glUniform4fv(effectWeightsX_, 16, wx);
    glUniform4fv(effectWeightsY_, 16, wy);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    return true;
}

bool GlesSprites::copy_color(GLuint source, int sourceW, int sourceH, GlesRenderTarget::Rect input,
                             GlesRenderTarget::Rect output, ColorFilter filter)
{
    if (!begin_effect(source, 3))
        return false;
    const int w = input.right - input.left, h = input.top - input.bottom;
    const int outputW = output.right - output.left, outputH = output.top - output.bottom;
    glViewport(output.left, output.bottom, outputW, outputH);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    const GLint sampling = filter == ColorFilter::Point ? GL_NEAREST : GL_LINEAR;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, sampling);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, sampling);
    const auto taps = [&](int from, int to) {
        return filter == ColorFilter::Area ? std::clamp(1 + (from - 1) / to, 1, 16) : 1;
    };
    glUniform4i(effectBox_, input.left, input.bottom, w, h);
    glUniform4i(effectFlare_, sourceW, sourceH, taps(w, outputW), taps(h, outputH));
    glUniform2f(effectSize_, outputW, outputH);
    glUniform2i(effectOrigin_, output.left, output.bottom);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    return true;
}
