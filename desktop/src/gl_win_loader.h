#ifndef VMP_GL_WIN_LOADER_H
#define VMP_GL_WIN_LOADER_H

#ifdef __APPLE__
#ifndef GLFW_INCLUDE_GLCOREARB
#define GLFW_INCLUDE_GLCOREARB
#endif
#ifndef GL_SILENCE_DEPRECATION
#define GL_SILENCE_DEPRECATION
#endif
#endif

#include <GLFW/glfw3.h>

#ifdef _WIN32

#include <cstddef>
#include <iostream>
#include <type_traits>

#ifndef APIENTRY
#define APIENTRY __stdcall
#endif

typedef char GLchar;
typedef ptrdiff_t GLsizeiptr;
typedef ptrdiff_t GLintptr;

#ifndef GL_FRAGMENT_SHADER
#define GL_FRAGMENT_SHADER 0x8B30
#endif
#ifndef GL_VERTEX_SHADER
#define GL_VERTEX_SHADER 0x8B31
#endif
#ifndef GL_COMPILE_STATUS
#define GL_COMPILE_STATUS 0x8B81
#endif
#ifndef GL_ARRAY_BUFFER
#define GL_ARRAY_BUFFER 0x8892
#endif
#ifndef GL_STATIC_DRAW
#define GL_STATIC_DRAW 0x88E4
#endif
#ifndef GL_DYNAMIC_DRAW
#define GL_DYNAMIC_DRAW 0x88E8
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
#ifndef GL_TEXTURE0
#define GL_TEXTURE0 0x84C0
#endif
#ifndef GL_TEXTURE1
#define GL_TEXTURE1 0x84C1
#endif
#ifndef GL_TEXTURE2
#define GL_TEXTURE2 0x84C2
#endif
#ifndef GL_BGR
#define GL_BGR 0x80E0
#endif
#ifndef GL_R16
#define GL_R16 0x822A
#endif
#ifndef GL_RG
#define GL_RG 0x8227
#endif
#ifndef GL_RG16
#define GL_RG16 0x822C
#endif
#ifndef GL_RED
#define GL_RED 0x1903
#endif
#ifndef GL_UNPACK_ROW_LENGTH
#define GL_UNPACK_ROW_LENGTH 0x0CF2
#endif

inline void (APIENTRY *glActiveTexture)(GLenum texture) = nullptr;
inline void (APIENTRY *glAttachShader)(GLuint program, GLuint shader) = nullptr;
inline void (APIENTRY *glBindBuffer)(GLenum target, GLuint buffer) = nullptr;
inline void (APIENTRY *glBindVertexArray)(GLuint array) = nullptr;
inline void (APIENTRY *glBufferData)(GLenum target, GLsizeiptr size, const void* data, GLenum usage) = nullptr;
inline void (APIENTRY *glCompileShader)(GLuint shader) = nullptr;
inline GLuint (APIENTRY *glCreateProgram)(void) = nullptr;
inline GLuint (APIENTRY *glCreateShader)(GLenum type) = nullptr;
inline void (APIENTRY *glDeleteBuffers)(GLsizei n, const GLuint* buffers) = nullptr;
inline void (APIENTRY *glDeleteProgram)(GLuint program) = nullptr;
inline void (APIENTRY *glDeleteShader)(GLuint shader) = nullptr;
inline void (APIENTRY *glDeleteVertexArrays)(GLsizei n, const GLuint* arrays) = nullptr;
inline void (APIENTRY *glEnableVertexAttribArray)(GLuint index) = nullptr;
inline void (APIENTRY *glGenBuffers)(GLsizei n, GLuint* buffers) = nullptr;
inline void (APIENTRY *glGenVertexArrays)(GLsizei n, GLuint* arrays) = nullptr;
inline void (APIENTRY *glGetShaderInfoLog)(GLuint shader, GLsizei bufSize, GLsizei* length, GLchar* infoLog) = nullptr;
inline void (APIENTRY *glGetShaderiv)(GLuint shader, GLenum pname, GLint* params) = nullptr;
inline GLint (APIENTRY *glGetUniformLocation)(GLuint program, const GLchar* name) = nullptr;
inline void (APIENTRY *glLinkProgram)(GLuint program) = nullptr;
inline void (APIENTRY *glShaderSource)(GLuint shader, GLsizei count, const GLchar* const* string, const GLint* length) = nullptr;
inline void (APIENTRY *glUniform1f)(GLint location, GLfloat v0) = nullptr;
inline void (APIENTRY *glUniform1i)(GLint location, GLint v0) = nullptr;
inline void (APIENTRY *glUniform2f)(GLint location, GLfloat v0, GLfloat v1) = nullptr;
inline void (APIENTRY *glUniform4f)(GLint location, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3) = nullptr;
inline void (APIENTRY *glUseProgram)(GLuint program) = nullptr;
inline void (APIENTRY *glVertexAttribPointer)(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const void* pointer) = nullptr;

/**
 * Loads OpenGL 2.0-3.3 entry points via GLFW on Windows where opengl32 only
 * exports OpenGL 1.1 symbols statically.
 */
inline bool vmp_init_gl_loader() {
    auto load = [](auto& fn, const char* name) -> bool {
        fn = reinterpret_cast<std::decay_t<decltype(fn)>>(glfwGetProcAddress(name));
        if (!fn) {
            std::cerr << "[VMP GL Error] Failed to load OpenGL function: " << name << std::endl;
            return false;
        }
        return true;
    };

    bool ok = true;
    ok &= load(glActiveTexture, "glActiveTexture");
    ok &= load(glAttachShader, "glAttachShader");
    ok &= load(glBindBuffer, "glBindBuffer");
    ok &= load(glBindVertexArray, "glBindVertexArray");
    ok &= load(glBufferData, "glBufferData");
    ok &= load(glCompileShader, "glCompileShader");
    ok &= load(glCreateProgram, "glCreateProgram");
    ok &= load(glCreateShader, "glCreateShader");
    ok &= load(glDeleteBuffers, "glDeleteBuffers");
    ok &= load(glDeleteProgram, "glDeleteProgram");
    ok &= load(glDeleteShader, "glDeleteShader");
    ok &= load(glDeleteVertexArrays, "glDeleteVertexArrays");
    ok &= load(glEnableVertexAttribArray, "glEnableVertexAttribArray");
    ok &= load(glGenBuffers, "glGenBuffers");
    ok &= load(glGenVertexArrays, "glGenVertexArrays");
    ok &= load(glGetShaderInfoLog, "glGetShaderInfoLog");
    ok &= load(glGetShaderiv, "glGetShaderiv");
    ok &= load(glGetUniformLocation, "glGetUniformLocation");
    ok &= load(glLinkProgram, "glLinkProgram");
    ok &= load(glShaderSource, "glShaderSource");
    ok &= load(glUniform1f, "glUniform1f");
    ok &= load(glUniform1i, "glUniform1i");
    ok &= load(glUniform2f, "glUniform2f");
    ok &= load(glUniform4f, "glUniform4f");
    ok &= load(glUseProgram, "glUseProgram");
    ok &= load(glVertexAttribPointer, "glVertexAttribPointer");
    return ok;
}

#else

inline bool vmp_init_gl_loader() {
    return true;
}

#endif // _WIN32

#endif // VMP_GL_WIN_LOADER_H
