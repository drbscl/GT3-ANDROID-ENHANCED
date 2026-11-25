#include "gles_flat_sprites.h"

#include "platform/log.h"

#include <cstddef>

namespace {

constexpr const char *kVertex = R"(#version 300 es
precision highp float;
precision highp int;
layout(location = 0) in uvec2 firstXY;
layout(location = 1) in uvec2 lastXY;
layout(location = 2) in vec4 lastRGBA;
uniform vec4 gsTransform;
flat out vec4 color;
void main() {
    uvec2 xy = uvec2((gl_VertexID & 1) == 0 ? firstXY.x : lastXY.x,
                     (gl_VertexID & 2) == 0 ? firstXY.y : lastXY.y);
    vec2 windowPx = (vec2(xy) - gsTransform.xy) * (1.0 / 16.0) + 0.5;
    gl_Position = vec4(windowPx * gsTransform.zw + vec2(-1.0, 1.0), 0.0, 1.0);
    color = lastRGBA;
}
)";

constexpr const char *kFragment = R"(#version 300 es
precision highp float;
flat in vec4 color;
layout(location = 0) out vec4 rgba;
void main() { rgba = color; }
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
    pclog::write("GLES flat sprites: %s", message);
    glDeleteShader(shader);
    return 0;
}

} // namespace

GlesFlatSprites::~GlesFlatSprites()
{
    glDeleteBuffers(1, &buffer_);
    glDeleteVertexArrays(1, &vao_);
    if (program_)
        glDeleteProgram(program_);
}

bool GlesFlatSprites::init()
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
        pclog::write("GLES flat sprites: %s", message);
        glDeleteProgram(program);
        return false;
    }

    using pgl::prim::GsVertex;
    // Upload the recorder's vertex pairs directly. Each GPU instance reads
    // two fixed-point coordinates and the kicking vertex's flat colour.
    constexpr GLsizei stride = 2 * sizeof(GsVertex);
    static_assert(offsetof(GsVertex, y) == offsetof(GsVertex, x) + sizeof(uint16_t));
    glGenVertexArrays(1, &vao_);
    glGenBuffers(1, &buffer_);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, buffer_);
    glVertexAttribIPointer(0, 2, GL_UNSIGNED_SHORT, stride, reinterpret_cast<const void *>(offsetof(GsVertex, x)));
    glVertexAttribIPointer(1, 2, GL_UNSIGNED_SHORT, stride,
                           reinterpret_cast<const void *>(sizeof(GsVertex) + offsetof(GsVertex, x)));
    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride,
                          reinterpret_cast<const void *>(sizeof(GsVertex) + offsetof(GsVertex, rgba)));
    for (GLuint i = 0; i < 3; ++i) {
        glEnableVertexAttribArray(i);
        glVertexAttribDivisor(i, 1);
    }
    GLenum error = glGetError();
    if (error != GL_NO_ERROR) {
        pclog::write("GLES flat sprites: vertex stream setup failed (0x%04X)", error);
        glDeleteBuffers(1, &buffer_);
        glDeleteVertexArrays(1, &vao_);
        glDeleteProgram(program);
        buffer_ = vao_ = 0;
        return false;
    }
    transform_ = glGetUniformLocation(program, "gsTransform");
    program_ = program;
    return true;
}

void GlesFlatSprites::draw(const pgl::prim::GsVertex *pairs, GLsizei spriteCount,
                           unsigned offsetX, unsigned offsetY, float gsWidth, float gsHeight)
{
    glUseProgram(program_);
    glUniform4f(transform_, static_cast<float>(offsetX), static_cast<float>(offsetY),
                2.0f / gsWidth, -2.0f / gsHeight);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, buffer_);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(spriteCount) * 2 * sizeof(*pairs), pairs, GL_STREAM_DRAW);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, spriteCount);
}
