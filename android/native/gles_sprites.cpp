#include "gles_sprites.h"

#include "platform/log.h"

#include <algorithm>
#include <cstddef>

namespace {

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
uniform bool projected;
uniform vec4 gsTransform;
uniform vec2 gsPixelCenter;
uniform vec2 gsDesignScale;
uniform vec2 gsDepth;
out vec4 color;
flat out vec4 flatColor;
out vec2 texel;
void main() {
    if (projected) {
        gl_Position = clipPosition;
        texel = clipST;
        color = clipColor * clipPosition.w;
        flatColor = clipColor;
        return;
    }
    uvec2 xy = uvec2((gl_VertexID & 1) == 0 ? firstXY.x : lastXY.x,
                     (gl_VertexID & 2) == 0 ? firstXY.y : lastXY.y);
    vec2 windowPx = (vec2(xy) - gsTransform.xy) * (1.0 / 16.0) + gsPixelCenter;
    float z = min(float(lastZ) * gsDepth.x, gsDepth.y);
    gl_Position = vec4(windowPx * gsTransform.zw + vec2(-1.0, 1.0), 2.0 * z - 1.0, 1.0);
    color = flatColor = lastRGBA;
    uvec2 uv = uvec2((gl_VertexID & 1) == 0 ? firstUV.x : lastUV.x,
                     (gl_VertexID & 2) == 0 ? firstUV.y : lastUV.y);
    vec2 delta = vec2(lastXY) - vec2(firstXY);
    vec2 duv = vec2(lastUV) - vec2(firstUV);
    vec2 slope = vec2(delta.x != 0.0 ? duv.x / delta.x : 0.0,
                      delta.y != 0.0 ? duv.y / delta.y : 0.0);
    texel = vec2(uv) * (1.0 / 16.0) + slope * (gsPixelCenter - 0.5 * gsDesignScale);
}
)";

constexpr const char *kFragment = R"(#version 300 es
precision highp float;
precision highp int;
in vec4 color;
flat in vec4 flatColor;
uniform bool gouraud;
in vec2 texel;
uniform highp sampler2D tex;
uniform ivec4 tfx; // function, use alpha, full vertex colour, linear
uniform ivec3 wrapU, wrapV; // mode, minimum/mask, maximum/fix
uniform ivec4 alphaTest; // gate, comparison, reference, force alpha high bit
uniform highp sampler2D destination;
uniform ivec3 blendEquation; // A, B and D RGB selectors
uniform ivec3 blendFactor; // C selector (-1: off), FIX, implicit destination alpha
uniform ivec2 destinationOrigin;
layout(location = 0) out vec4 rgba;

int wrap(int coord, int size, ivec3 mode) {
    if (mode.x == 0) return coord & (size - 1);
    if (mode.x == 1) return clamp(coord, 0, size - 1);
    if (mode.x == 2) return min(min(max(coord, mode.y), mode.z), size - 1);
    return ((coord & mode.y) | mode.z) & (size - 1);
}

vec4 readTexel(ivec2 uv, ivec2 size) {
    return texelFetch(tex, ivec2(wrap(uv.x, size.x, wrapU), wrap(uv.y, size.y, wrapV)), 0);
}

vec4 sampleGS() {
    ivec2 size = textureSize(tex, 0);
    if (tfx.w == 0)
        return readTexel(ivec2(floor(texel)), size);
    vec2 uv = texel - 0.5;
    ivec2 xy = ivec2(floor(uv));
    vec2 weight = fract(uv);
    return mix(mix(readTexel(xy, size), readTexel(xy + ivec2(1, 0), size), weight.x),
               mix(readTexel(xy + ivec2(0, 1), size), readTexel(xy + 1, size), weight.x), weight.y);
}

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

ivec3 selectColor(int mode, ivec3 src, ivec3 dst) {
    return mode == 0 ? src : mode == 1 ? dst : ivec3(0);
}

void main() {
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
    if (alphaTest.x != 0) {
        bool passed = testAlpha(int(c.a), alphaTest.z, alphaTest.y);
        if (passed != (alphaTest.x == 1)) discard;
    }
    if (blendFactor.x >= 0) {
        ivec4 d = ivec4(texelFetch(destination, ivec2(gl_FragCoord.xy) - destinationOrigin, 0) * 255.0 + 0.5);
        int factor = blendFactor.x == 0 ? int(c.a) :
                     blendFactor.x == 1 ? (blendFactor.z != 0 ? 128 : d.a) : blendFactor.y;
        ivec3 src = ivec3(c.rgb);
        ivec3 a = selectColor(blendEquation.x, src, d.rgb);
        ivec3 b = selectColor(blendEquation.y, src, d.rgb);
        ivec3 offset = selectColor(blendEquation.z, src, d.rgb);
        c.rgb = vec3(clamp((((a - b) * factor) >> 7) + offset, ivec3(0), ivec3(255)));
    }
    if (alphaTest.w != 0)
        c.a = float(int(c.a) | 128);
    rgba = c * (1.0 / 255.0);
}
)";

GLuint compile(GLenum type, const char *source)
{
    GLuint shader = glCreateShader(type);
    if (!shader)
        return 0;
    glShaderSource(shader, 1, &source, nullptr);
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

} // namespace

GlesSprites::~GlesSprites()
{
    glDeleteBuffers(1, &buffer_);
    glDeleteVertexArrays(1, &vao_);
    if (triangleVao_)
        glDeleteVertexArrays(1, &triangleVao_);
    if (destination_)
        glDeleteTextures(1, &destination_);
    if (program_)
        glDeleteProgram(program_);
}

bool GlesSprites::init()
{
    if (program_)
        return true;
    GLuint vs = compile(GL_VERTEX_SHADER, kVertex);
    if (!vs)
        return false;
    GLuint fs = compile(GL_FRAGMENT_SHADER, kFragment);
    if (!fs) {
        glDeleteShader(vs);
        return false;
    }
    GLuint program = glCreateProgram();
    if (!program) {
        glDeleteShader(vs);
        glDeleteShader(fs);
        return false;
    }
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glLinkProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint linked = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char message[1024]{};
        glGetProgramInfoLog(program, sizeof(message), nullptr, message);
        pclog::write("GLES sprites: %s", message);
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
    glBindVertexArray(vao_);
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
    glBindVertexArray(triangleVao_);
    glBindBuffer(GL_ARRAY_BUFFER, buffer_);
    glVertexAttribPointer(6, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<const void *>(offsetof(Vertex, xyzw)));
    glVertexAttribPointer(7, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<const void *>(offsetof(Vertex, st)));
    glVertexAttribPointer(8, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex), reinterpret_cast<const void *>(offsetof(Vertex, rgba)));
    for (GLuint i = 6; i <= 8; ++i)
        glEnableVertexAttribArray(i);
    GLenum error = glGetError();
    if (error != GL_NO_ERROR) {
        pclog::write("GLES sprites: vertex stream setup failed (0x%04X)", error);
        glDeleteBuffers(1, &buffer_);
        glDeleteVertexArrays(1, &vao_);
        glDeleteVertexArrays(1, &triangleVao_);
        glDeleteProgram(program);
        buffer_ = vao_ = triangleVao_ = 0;
        return false;
    }
    transform_ = glGetUniformLocation(program, "gsTransform");
    pixelCenter_ = glGetUniformLocation(program, "gsPixelCenter");
    designScale_ = glGetUniformLocation(program, "gsDesignScale");
    textureMode_ = glGetUniformLocation(program, "tfx");
    clampU_ = glGetUniformLocation(program, "wrapU");
    clampV_ = glGetUniformLocation(program, "wrapV");
    depthScale_ = glGetUniformLocation(program, "gsDepth");
    alphaTest_ = glGetUniformLocation(program, "alphaTest");
    blendEquation_ = glGetUniformLocation(program, "blendEquation");
    blendFactor_ = glGetUniformLocation(program, "blendFactor");
    destinationOrigin_ = glGetUniformLocation(program, "destinationOrigin");
    projected_ = glGetUniformLocation(program, "projected");
    gouraud_ = glGetUniformLocation(program, "gouraud");
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "destination"), 1);
    program_ = program;
    return true;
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
    glUseProgram(program_);
    glUniform4f(transform_, static_cast<float>(view.offsetX), static_cast<float>(view.offsetY),
                2.0f / view.gsWidth, -2.0f / view.gsHeight);
    // GLES's lower-left origin reverses the horizontal-edge tie from D3D.
    // Bias the y edge in by one GLES subpixel so integer GS rows start at
    // their leading edge and end before the next sprite's first sample.
    glUniform2f(pixelCenter_, 0.5f * view.gsWidth / view.pixelWidth,
                (0.5f - 1.0f / 16.0f) * view.gsHeight / view.pixelHeight);
    glUniform2f(designScale_, view.designX, view.designY);
    glUniform2f(depthScale_, pgl::prim::depthOf(1, view.zPsm), pgl::prim::depthOf(UINT32_MAX, view.zPsm));
    glUniform1i(projected_, false);
    glUniform1i(gouraud_, false);
    fragment_state(texture, alpha, blend);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, buffer_);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(spriteCount) * 2 * sizeof(*pairs), pairs, GL_STREAM_DRAW);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, spriteCount);
}

void GlesSprites::load_triangles(const Vertex *vertices, GLsizei count)
{
    glBindBuffer(GL_ARRAY_BUFFER, buffer_);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(count) * sizeof(*vertices), vertices, GL_STREAM_DRAW);
}

void GlesSprites::draw_triangles(GLenum mode, GLint first, GLsizei count, bool gouraud, const Texture *texture,
                                 const Alpha &alpha, const Blend *blend)
{
    glUseProgram(program_);
    glUniform1i(projected_, true);
    glUniform1i(gouraud_, gouraud);
    fragment_state(texture, &alpha, blend);
    glBindVertexArray(triangleVao_);
    glDrawArrays(mode, first, count);
}

void GlesSprites::fragment_state(const Texture *texture, const Alpha *alpha, const Blend *blend)
{
    if (alpha)
        glUniform4i(alphaTest_, static_cast<int>(alpha->gate), static_cast<int>(alpha->compare),
                    alpha->reference, alpha->forceHighBit);
    else
        glUniform4i(alphaTest_, 0, 0, 0, 0);
    if (blend) {
        const auto &b = blend->equation;
        glUniform3i(blendEquation_, b.a, b.b, b.d);
        glUniform3i(blendFactor_, b.c, b.fix, blend->opaqueDestination);
        glUniform2i(destinationOrigin_, blend->left, blend->bottom);
    } else {
        glUniform3i(blendFactor_, -1, 0, 0);
    }
    if (texture) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, texture->id); // sampler's default unit is zero
        glUniform4i(textureMode_, texture->function, texture->useAlpha, texture->fullColor, texture->linear);
        const auto &clamp = texture->clamp;
        glUniform3i(clampU_, clamp.wms, clamp.minu, clamp.maxu);
        glUniform3i(clampV_, clamp.wmt, clamp.minv, clamp.maxv);
    } else {
        glUniform4i(textureMode_, -1, 0, 0, 0);
    }
}
