#include "shader_renderer.h"
#include "material_icons_data.h"
#include "seek_icons_data.h"
#include "app_icon_data.h"
#include "font_data.h"
#include <vector>
#include <fstream>
#include <filesystem>
#include <cmath>
#include <algorithm>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include <ft2build.h>
#include FT_FREETYPE_H
#if __has_include(<fribidi.h>)
#include <fribidi.h>
#else
#include <fribidi/fribidi.h>
#endif

static std::string fmt_time_short(double sec, bool force_hours = false) {
    int total = static_cast<int>(std::max(0.0, sec));
    int m = (total % 3600) / 60;
    int s = total % 60;
    int h = total / 3600;
    char buf[32];
    if (h > 0 || force_hours) {
        snprintf(buf, sizeof(buf), "%02d:%02d:%02d", h, m, s);
    } else {
        snprintf(buf, sizeof(buf), "%02d:%02d", m, s);
    }
    return std::string(buf);
}

// Vertex Shader with Zoom and Pan Matrix transformation
static const char* vertex_shader_src = R"(
#version 330 core
layout (location = 0) in vec2 aPos;
layout (location = 1) in vec2 aTexCoord;

out vec2 TexCoord;

uniform vec2 uScale;
uniform float uZoom;
uniform vec2 uPan;

void main() {
    vec2 pos = (aPos * uScale * uZoom) + uPan;
    gl_Position = vec4(pos, 0.0, 1.0);
    TexCoord = aTexCoord;
}
)";

// Fragment Shader with BT.709 / BT.2020 YUV -> RGB + GPU CAS Adaptive Sharpening + ACES Filmic Tone Mapping
static const char* fragment_shader_src = R"(
#version 330 core
in vec2 TexCoord;
out vec4 FragColor;

uniform sampler2D texY;
uniform sampler2D texU;
uniform sampler2D texV;
uniform sampler2D texUV;
uniform int formatMode; // 0 = YUV420P / YUV10, 1 = NV12 / P010, 2 = RGB / RGBA
uniform bool enableHDR;
uniform bool enableSharpness;
uniform float sharpnessStrength;
uniform vec2 uTexSize;
uniform float uBrightness;
uniform float uContrast;
uniform float uSaturation;

// Sample YUV/RGB to standard linear RGB color
vec3 sample_rgb(vec2 uv) {
    if (formatMode == 0 || formatMode == 3) {
        // Planar YUV420P (8-bit) or YUV420P10 (10-bit planar)
        // 10-bit samples are in 0..1023; when uploaded to GL_R16, GL divides by 65535,
        // so scaling by (65535.0 / 1023.0) ~ 64.06158 restores the [0, 1] range.
        float scale = (formatMode == 3) ? 64.06158 : 1.0;
        float y = (clamp(texture(texY, uv).r * scale, 0.0, 1.0) - 0.062745) * 1.16438;
        float u = (clamp(texture(texU, uv).r * scale, 0.0, 1.0) - 0.5) * 1.13839;
        float v = (clamp(texture(texV, uv).r * scale, 0.0, 1.0) - 0.5) * 1.13839;

        if (enableHDR) {
            // BT.2020 Limited to RGB Matrix
            float r = y + 1.4746 * v;
            float g = y - 0.16455 * u - 0.57135 * v;
            float b = y + 1.8814 * u;
            return clamp(vec3(r, g, b), 0.0, 1.0);
        } else {
            // BT.709 Limited to RGB Matrix
            float r = y + 1.5748 * v;
            float g = y - 0.1873 * u - 0.4681 * v;
            float b = y + 1.8556 * u;
            return clamp(vec3(r, g, b), 0.0, 1.0);
        }
    } else if (formatMode == 1) {
        // NV12 / P010: Y plane + Interleaved UV plane
        float y = (texture(texY, uv).r - 0.062745) * 1.16438;
        vec2 uv_val = texture(texUV, uv).rg;
        float u = (uv_val.r - 0.5) * 1.13839;
        float v = (uv_val.g - 0.5) * 1.13839;

        if (enableHDR) {
            // BT.2020 Limited to RGB Matrix
            float r = y + 1.4746 * v;
            float g = y - 0.16455 * u - 0.57135 * v;
            float b = y + 1.8814 * u;
            return clamp(vec3(r, g, b), 0.0, 1.0);
        } else {
            // BT.709 Limited to RGB Matrix
            float r = y + 1.5748 * v;
            float g = y - 0.1873 * u - 0.4681 * v;
            float b = y + 1.8556 * u;
            return clamp(vec3(r, g, b), 0.0, 1.0);
        }
    } else {
        return texture(texY, uv).rgb;
    }
}

// Contrast-Adaptive Sharpening (CAS) Filter
vec3 apply_cas(vec2 uv) {
    vec2 inv_size = vec2(1.0 / max(1.0, uTexSize.x), 1.0 / max(1.0, uTexSize.y));

    vec3 c = sample_rgb(uv);
    vec3 n = sample_rgb(uv + vec2(0.0, -inv_size.y));
    vec3 s = sample_rgb(uv + vec2(0.0, inv_size.y));
    vec3 w = sample_rgb(uv + vec2(-inv_size.x, 0.0));
    vec3 e = sample_rgb(uv + vec2(inv_size.x, 0.0));

    // Perceived luminance coefficients (BT.709) for consistent edge contrast
    const vec3 luma_weights = vec3(0.2126, 0.7152, 0.0722);
    float c_luma = dot(c, luma_weights);
    float n_luma = dot(n, luma_weights);
    float s_luma = dot(s, luma_weights);
    float w_luma = dot(w, luma_weights);
    float e_luma = dot(e, luma_weights);

    float min_luma = min(c_luma, min(min(n_luma, s_luma), min(w_luma, e_luma)));
    float max_luma = max(c_luma, max(max(n_luma, s_luma), max(w_luma, e_luma)));
    float diff = max_luma - min_luma;

    // Noise and subtle gradient floor: prevent amplifying smooth fog, smoke, gradients,
    // and compression block boundaries into coarse artifacts.
    if (diff < 0.008) {
        return c;
    }

    // Adaptive contrast weight based on distance to limits
    float amp = clamp(min(min_luma, 1.0 - max_luma) / (diff + 0.0001), 0.0, 1.0);
    // Smooth transition near noise floor to avoid harsh transition lines
    float fade = smoothstep(0.008, 0.04, diff);
    // Max sharpening weight clamped cleanly to prevent ringing and denominator collapse
    float w_cas = -sqrt(amp) * (sharpnessStrength * 0.18) * fade;

    vec3 sharp_rgb = (c + (n + s + w + e) * w_cas) / (1.0 + 4.0 * w_cas);
    return clamp(sharp_rgb, 0.0, 1.0);
}

// Color Grading adjustment (Brightness, Contrast, Saturation)
vec3 apply_color_grading(vec3 col) {
    col += uBrightness;
    col = (col - 0.5) * uContrast + 0.5;
    float gray = dot(col, vec3(0.2126, 0.7152, 0.0722));
    col = mix(vec3(gray), col, uSaturation);
    return clamp(col, 0.0, 1.0);
}

// ACES Filmic Tone Mapping Curve for High Dynamic Range content
vec3 hdr_tone_map(vec3 x) {
    if (!enableHDR) return x;
    float a = 2.51;
    float b = 0.03;
    float c = 2.43;
    float d = 0.59;
    float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

void main() {
    vec3 rgb;
    if (enableSharpness && sharpnessStrength > 0.01 && uTexSize.x > 1.0) {
        rgb = apply_cas(TexCoord);
    } else {
        rgb = sample_rgb(TexCoord);
    }
    rgb = apply_color_grading(rgb);
    rgb = hdr_tone_map(rgb);
    FragColor = vec4(rgb, 1.0);
}
)";

ShaderRenderer::ShaderRenderer() {}

ShaderRenderer::~ShaderRenderer() {
    if (vao) glDeleteVertexArrays(1, &vao);
    if (vbo) glDeleteBuffers(1, &vbo);
    if (ui_vao) glDeleteVertexArrays(1, &ui_vao);
    if (ui_vbo) glDeleteBuffers(1, &ui_vbo);
    if (y_texture) glDeleteTextures(1, &y_texture);
    if (u_texture) glDeleteTextures(1, &u_texture);
    if (v_texture) glDeleteTextures(1, &v_texture);
    if (uv_texture) glDeleteTextures(1, &uv_texture);
    if (thumbnail_texture) glDeleteTextures(1, &thumbnail_texture);
    if (tex_icon_play) glDeleteTextures(1, &tex_icon_play);
    if (tex_icon_pause) glDeleteTextures(1, &tex_icon_pause);
    if (tex_icon_replay5) glDeleteTextures(1, &tex_icon_replay5);
    if (tex_icon_forward5) glDeleteTextures(1, &tex_icon_forward5);
    if (tex_icon_fullscreen) glDeleteTextures(1, &tex_icon_fullscreen);
    if (tex_icon_fullscreen_exit) glDeleteTextures(1, &tex_icon_fullscreen_exit);
    if (tex_icon_indicator) glDeleteTextures(1, &tex_icon_indicator);
    if (tex_icon_stats) glDeleteTextures(1, &tex_icon_stats);
    if (tex_icon_arrow_back) glDeleteTextures(1, &tex_icon_arrow_back);
    if (tex_icon_app) glDeleteTextures(1, &tex_icon_app);
    cleanup_font_engine();
    if (shader_program) glDeleteProgram(shader_program);
    if (ui_shader_program) glDeleteProgram(ui_shader_program);
}

GLuint ShaderRenderer::compile_shader(GLenum type, const char* source) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);

    GLint success;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
    if (!success) {
        char infoLog[512];
        glGetShaderInfoLog(shader, 512, NULL, infoLog);
        std::cerr << "[VMP Shader Error]: " << infoLog << std::endl;
    }
    return shader;
}

static const char* ui_vertex_shader_src = R"(
#version 330 core
layout (location = 0) in vec2 aPos;
layout (location = 1) in vec2 aTexCoord;

out vec2 TexCoord;
uniform vec2 uScreenSize;

void main() {
    vec2 ndc = (aPos / uScreenSize) * 2.0 - 1.0;
    ndc.y = -ndc.y;
    gl_Position = vec4(ndc, 0.0, 1.0);
    TexCoord = aTexCoord;
}
)";

static const char* ui_fragment_shader_src = R"(
#version 330 core
in vec2 TexCoord;
out vec4 FragColor;

uniform sampler2D uTex;
uniform bool uUseTex;
uniform bool uIsCircle;
uniform bool uIsRing;
uniform bool uIsRadialGlow;
uniform bool uIsRoundedRect;
uniform vec2 uRectSize;
uniform float uRadius;
uniform float uRingThickness;
uniform float uGlowFalloff;
uniform vec4 uColor;
uniform float uAlpha;

void main() {
    if (uIsRadialGlow) {
        float dist = distance(TexCoord, vec2(0.5, 0.5)) * 2.0;
        if (dist >= 1.0) discard;
        float glow = pow(max(1.0 - dist, 0.0), max(uGlowFalloff, 0.5));
        FragColor = vec4(uColor.rgb, uColor.a * uAlpha * glow);
    } else if (uIsRing) {
        float dist_px = distance(TexCoord, vec2(0.5, 0.5)) * uRectSize.x;
        float half_r = uRectSize.x * 0.5;
        float target_r = half_r - uRingThickness * 0.5 - 1.0;
        float d = abs(dist_px - target_r) - uRingThickness * 0.5;
        float delta = max(fwidth(d), 0.75);
        float alpha = 1.0 - smoothstep(-delta, delta, d);
        if (alpha <= 0.0) discard;
        FragColor = vec4(uColor.rgb, uColor.a * uAlpha * alpha);
    } else if (uIsCircle) {
        vec2 center = vec2(0.5, 0.5);
        float dist = distance(TexCoord, center);
        if (dist > 0.5) discard;
        float delta = fwidth(dist);
        float alpha = 1.0 - smoothstep(0.5 - delta, 0.5, dist);
        FragColor = vec4(uColor.rgb, uColor.a * uAlpha * alpha);
    } else if (uIsRoundedRect) {
        vec2 p = (TexCoord - 0.5) * uRectSize;
        float r = min(uRadius, min(uRectSize.x, uRectSize.y) * 0.5);
        vec2 b = uRectSize * 0.5 - vec2(r);
        vec2 q = abs(p) - b;
        float dist = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
        float delta = fwidth(dist);
        float alpha = 1.0 - smoothstep(-delta, delta, dist);
        if (alpha <= 0.0) discard;
        if (uUseTex) {
            vec4 texColor = texture(uTex, TexCoord);
            FragColor = vec4(uColor.rgb * texColor.rgb, texColor.a * uColor.a * uAlpha * alpha);
        } else {
            FragColor = vec4(uColor.rgb, uColor.a * uAlpha * alpha);
        }
    } else if (uUseTex) {
        vec4 texColor = texture(uTex, TexCoord);
        FragColor = vec4(uColor.rgb * texColor.rgb, texColor.a * uColor.a * uAlpha);
    } else {
        FragColor = vec4(uColor.rgb, uColor.a * uAlpha);
    }
}
)";

bool ShaderRenderer::init_gl_shaders() {
    if (!vmp_init_gl_loader()) {
        return false;
    }

    GLuint vs = compile_shader(GL_VERTEX_SHADER, vertex_shader_src);
    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, fragment_shader_src);

    shader_program = glCreateProgram();
    glAttachShader(shader_program, vs);
    glAttachShader(shader_program, fs);
    glLinkProgram(shader_program);

    glDeleteShader(vs);
    glDeleteShader(fs);

    // Cache video shader uniform locations once to avoid per-frame driver lookups
    loc_vid_scale = glGetUniformLocation(shader_program, "uScale");
    loc_vid_zoom = glGetUniformLocation(shader_program, "uZoom");
    loc_vid_pan = glGetUniformLocation(shader_program, "uPan");
    loc_vid_format_mode = glGetUniformLocation(shader_program, "formatMode");
    loc_vid_enable_hdr = glGetUniformLocation(shader_program, "enableHDR");
    loc_vid_enable_sharpness = glGetUniformLocation(shader_program, "enableSharpness");
    loc_vid_sharpness_strength = glGetUniformLocation(shader_program, "sharpnessStrength");
    loc_vid_tex_size = glGetUniformLocation(shader_program, "uTexSize");
    loc_vid_brightness = glGetUniformLocation(shader_program, "uBrightness");
    loc_vid_contrast = glGetUniformLocation(shader_program, "uContrast");
    loc_vid_saturation = glGetUniformLocation(shader_program, "uSaturation");
    loc_vid_tex_y = glGetUniformLocation(shader_program, "texY");
    loc_vid_tex_u = glGetUniformLocation(shader_program, "texU");
    loc_vid_tex_v = glGetUniformLocation(shader_program, "texV");
    loc_vid_tex_uv = glGetUniformLocation(shader_program, "texUV");

    // Setup UI Shaders
    GLuint uvs = compile_shader(GL_VERTEX_SHADER, ui_vertex_shader_src);
    GLuint ufs = compile_shader(GL_FRAGMENT_SHADER, ui_fragment_shader_src);
    ui_shader_program = glCreateProgram();
    glAttachShader(ui_shader_program, uvs);
    glAttachShader(ui_shader_program, ufs);
    glLinkProgram(ui_shader_program);
    glDeleteShader(uvs);
    glDeleteShader(ufs);

    // Cache UI shader uniform locations once
    loc_ui_screen_size = glGetUniformLocation(ui_shader_program, "uScreenSize");
    loc_ui_tex = glGetUniformLocation(ui_shader_program, "uTex");
    loc_ui_use_tex = glGetUniformLocation(ui_shader_program, "uUseTex");
    loc_ui_is_circle = glGetUniformLocation(ui_shader_program, "uIsCircle");
    loc_ui_is_ring = glGetUniformLocation(ui_shader_program, "uIsRing");
    loc_ui_is_radial_glow = glGetUniformLocation(ui_shader_program, "uIsRadialGlow");
    loc_ui_is_rounded_rect = glGetUniformLocation(ui_shader_program, "uIsRoundedRect");
    loc_ui_rect_size = glGetUniformLocation(ui_shader_program, "uRectSize");
    loc_ui_radius = glGetUniformLocation(ui_shader_program, "uRadius");
    loc_ui_ring_thickness = glGetUniformLocation(ui_shader_program, "uRingThickness");
    loc_ui_glow_falloff = glGetUniformLocation(ui_shader_program, "uGlowFalloff");
    loc_ui_color = glGetUniformLocation(ui_shader_program, "uColor");
    loc_ui_alpha = glGetUniformLocation(ui_shader_program, "uAlpha");

    glGenVertexArrays(1, &ui_vao);
    glGenBuffers(1, &ui_vbo);
    glBindVertexArray(ui_vao);
    glBindBuffer(GL_ARRAY_BUFFER, ui_vbo);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)(2 * sizeof(float)));
    glEnableVertexAttribArray(1);

    auto create_icon_tex = [](const uint8_t* rgba, int sz) {
        GLuint tex;
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, sz, sz, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        return tex;
    };

    tex_icon_play = create_icon_tex(ICON_PLAY_RGBA, ICON_SIZE);
    tex_icon_pause = create_icon_tex(ICON_PAUSE_RGBA, ICON_SIZE);
    tex_icon_replay5 = create_icon_tex(ICON_REPLAY5_RGBA, ICON_SIZE);
    tex_icon_forward5 = create_icon_tex(ICON_FORWARD5_RGBA, ICON_SIZE);
    tex_icon_fullscreen = create_icon_tex(ICON_FULLSCREEN_RGBA, ICON_SIZE);
    tex_icon_fullscreen_exit = create_icon_tex(ICON_FULLSCREEN_EXIT_RGBA, ICON_SIZE);
    tex_icon_indicator = create_icon_tex(ICON_INDICATOR_RGBA, ICON_SIZE);
    tex_icon_stats = create_icon_tex(ICON_STATS_RGBA, ICON_SIZE);
    tex_icon_arrow_back = create_icon_tex(ICON_ARROW_BACK_RGBA, ICON_SIZE);
    tex_icon_app = create_icon_tex(VMP_APP_ICON_RGBA, VMP_APP_ICON_SIZE);

    init_font_engine();

    float vertices[] = {
        // positions   // tex coords
        -1.0f,  1.0f,  0.0f, 0.0f,
        -1.0f, -1.0f,  0.0f, 1.0f,
         1.0f, -1.0f,  1.0f, 1.0f,

        -1.0f,  1.0f,  0.0f, 0.0f,
         1.0f, -1.0f,  1.0f, 1.0f,
         1.0f,  1.0f,  1.0f, 0.0f
    };

    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vbo);

    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);

    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(0);

    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)(2 * sizeof(float)));
    glEnableVertexAttribArray(1);

    GLuint textures[4];
    glGenTextures(4, textures);
    y_texture = textures[0];
    u_texture = textures[1];
    v_texture = textures[2];
    uv_texture = textures[3];

    auto setup_tex = [](GLuint tex) {
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    };

    setup_tex(y_texture);
    setup_tex(u_texture);
    setup_tex(v_texture);
    setup_tex(uv_texture);

    clear_video_frame();

    std::cout << "[VMP Engine] Advanced GLSL NV12/YUV & HDR Tone Mapping Loaded." << std::endl;
    return true;
}

void ShaderRenderer::clear_video_frame() {
    has_video_frame = false;
    current_width = 0;
    current_height = 0;
    allocated_width = 0;
    allocated_height = 0;
    allocated_format = -1;

    // Reset textures with 1x1 black pixels (Y=16, U=128, V=128 in YUV space = Pure RGB Black)
    // This provides an impenetrable guard against green-screen artifacts in case of uninitialized sampling.
    uint8_t black_y = 16;
    uint8_t black_u = 128;
    uint8_t black_v = 128;
    uint8_t black_uv[2] = {128, 128};

    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);

    if (y_texture) {
        glBindTexture(GL_TEXTURE_2D, y_texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RED, 1, 1, 0, GL_RED, GL_UNSIGNED_BYTE, &black_y);
    }
    if (u_texture) {
        glBindTexture(GL_TEXTURE_2D, u_texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RED, 1, 1, 0, GL_RED, GL_UNSIGNED_BYTE, &black_u);
    }
    if (v_texture) {
        glBindTexture(GL_TEXTURE_2D, v_texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RED, 1, 1, 0, GL_RED, GL_UNSIGNED_BYTE, &black_v);
    }
    if (uv_texture) {
        glBindTexture(GL_TEXTURE_2D, uv_texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RG, 1, 1, 0, GL_RG, GL_UNSIGNED_BYTE, black_uv);
    }
}

void ShaderRenderer::set_transform(float zoom, float pan_x, float pan_y) {
    zoom_scale = zoom;
    pan_offset_x = pan_x;
    pan_offset_y = pan_y;
}

void ShaderRenderer::upload_yuv_frame(uint8_t* y_plane, uint8_t* u_plane, uint8_t* v_plane,
                                      int y_stride, int u_stride, int v_stride,
                                      int width, int height) {
    format_mode = 0; // YUV420P
    current_width = width;
    current_height = height;

    bool size_changed = (width != allocated_width || height != allocated_height || allocated_format != 0);
    if (size_changed) {
        allocated_width = width;
        allocated_height = height;
        allocated_format = 0;
    }

    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    glPixelStorei(GL_UNPACK_ROW_LENGTH, y_stride);
    glBindTexture(GL_TEXTURE_2D, y_texture);
    if (size_changed) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RED, width, height, 0, GL_RED, GL_UNSIGNED_BYTE, y_plane);
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RED, GL_UNSIGNED_BYTE, y_plane);
    }

    glPixelStorei(GL_UNPACK_ROW_LENGTH, u_stride);
    glBindTexture(GL_TEXTURE_2D, u_texture);
    if (size_changed) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RED, width / 2, height / 2, 0, GL_RED, GL_UNSIGNED_BYTE, u_plane);
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width / 2, height / 2, GL_RED, GL_UNSIGNED_BYTE, u_plane);
    }

    glPixelStorei(GL_UNPACK_ROW_LENGTH, v_stride);
    glBindTexture(GL_TEXTURE_2D, v_texture);
    if (size_changed) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RED, width / 2, height / 2, 0, GL_RED, GL_UNSIGNED_BYTE, v_plane);
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width / 2, height / 2, GL_RED, GL_UNSIGNED_BYTE, v_plane);
    }

    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    has_video_frame = true;
}

void ShaderRenderer::upload_nv12_frame(uint8_t* y_plane, uint8_t* uv_plane,
                                       int y_stride, int uv_stride,
                                       int width, int height) {
    format_mode = 1; // NV12
    current_width = width;
    current_height = height;

    bool size_changed = (width != allocated_width || height != allocated_height || allocated_format != 1);
    if (size_changed) {
        allocated_width = width;
        allocated_height = height;
        allocated_format = 1;
    }

    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    // Upload Y Plane (GL_RED, width x height)
    glPixelStorei(GL_UNPACK_ROW_LENGTH, y_stride);
    glBindTexture(GL_TEXTURE_2D, y_texture);
    if (size_changed) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RED, width, height, 0, GL_RED, GL_UNSIGNED_BYTE, y_plane);
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RED, GL_UNSIGNED_BYTE, y_plane);
    }

    // Upload Interleaved UV Plane (GL_RG, width/2 x height/2)
    // Note: uv_stride is in bytes. Each pixel has 2 bytes (RG), so row length in pixels is uv_stride / 2
    glPixelStorei(GL_UNPACK_ROW_LENGTH, uv_stride / 2);
    glBindTexture(GL_TEXTURE_2D, uv_texture);
    if (size_changed) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RG, width / 2, height / 2, 0, GL_RG, GL_UNSIGNED_BYTE, uv_plane);
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width / 2, height / 2, GL_RG, GL_UNSIGNED_BYTE, uv_plane);
    }

    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    has_video_frame = true;
}

void ShaderRenderer::upload_p010_frame(uint8_t* y_plane, uint8_t* uv_plane,
                                       int y_stride, int uv_stride,
                                       int width, int height) {
    format_mode = 1; // P010 uses NV12 shader sampling path (with 16-bit textures)
    current_width = width;
    current_height = height;

    bool size_changed = (width != allocated_width || height != allocated_height || allocated_format != 3);
    if (size_changed) {
        allocated_width = width;
        allocated_height = height;
        allocated_format = 3;
    }

    glPixelStorei(GL_UNPACK_ALIGNMENT, 2);

    // Upload 16-bit Y Plane (GL_R16, width x height)
    // Note: y_stride is in bytes. Each pixel is 2 bytes (uint16), so pixel stride is y_stride / 2
    glPixelStorei(GL_UNPACK_ROW_LENGTH, y_stride / 2);
    glBindTexture(GL_TEXTURE_2D, y_texture);
    if (size_changed) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R16, width, height, 0, GL_RED, GL_UNSIGNED_SHORT, y_plane);
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RED, GL_UNSIGNED_SHORT, y_plane);
    }

    // Upload 16-bit Interleaved UV Plane (GL_RG16, width/2 x height/2)
    // Note: uv_stride is in bytes. Each UV pair is 4 bytes (2x uint16), so RG row length is uv_stride / 4
    glPixelStorei(GL_UNPACK_ROW_LENGTH, uv_stride / 4);
    glBindTexture(GL_TEXTURE_2D, uv_texture);
    if (size_changed) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RG16, width / 2, height / 2, 0, GL_RG, GL_UNSIGNED_SHORT, uv_plane);
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width / 2, height / 2, GL_RG, GL_UNSIGNED_SHORT, uv_plane);
    }

    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    has_video_frame = true;
}

void ShaderRenderer::upload_yuv10_frame(uint8_t* y_plane, uint8_t* u_plane, uint8_t* v_plane,
                                        int y_stride, int u_stride, int v_stride,
                                        int width, int height) {
    format_mode = 3; // 10-bit Planar YUV (YUV420P10)
    current_width = width;
    current_height = height;

    bool size_changed = (width != allocated_width || height != allocated_height || allocated_format != 4);
    if (size_changed) {
        allocated_width = width;
        allocated_height = height;
        allocated_format = 4;
    }

    glPixelStorei(GL_UNPACK_ALIGNMENT, 2);

    glPixelStorei(GL_UNPACK_ROW_LENGTH, y_stride / 2);
    glBindTexture(GL_TEXTURE_2D, y_texture);
    if (size_changed) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R16, width, height, 0, GL_RED, GL_UNSIGNED_SHORT, y_plane);
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RED, GL_UNSIGNED_SHORT, y_plane);
    }

    glPixelStorei(GL_UNPACK_ROW_LENGTH, u_stride / 2);
    glBindTexture(GL_TEXTURE_2D, u_texture);
    if (size_changed) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R16, width / 2, height / 2, 0, GL_RED, GL_UNSIGNED_SHORT, u_plane);
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width / 2, height / 2, GL_RED, GL_UNSIGNED_SHORT, u_plane);
    }

    glPixelStorei(GL_UNPACK_ROW_LENGTH, v_stride / 2);
    glBindTexture(GL_TEXTURE_2D, v_texture);
    if (size_changed) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R16, width / 2, height / 2, 0, GL_RED, GL_UNSIGNED_SHORT, v_plane);
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width / 2, height / 2, GL_RED, GL_UNSIGNED_SHORT, v_plane);
    }

    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    has_video_frame = true;
}

void ShaderRenderer::upload_rgb_frame(uint8_t* rgb_data, int width, int height) {
    format_mode = 2; // RGB
    current_width = width;
    current_height = height;

    bool size_changed = (width != allocated_width || height != allocated_height || allocated_format != 2);
    if (size_changed) {
        allocated_width = width;
        allocated_height = height;
        allocated_format = 2;
    }

    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glBindTexture(GL_TEXTURE_2D, y_texture);
    if (size_changed) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, width, height, 0, GL_RGB, GL_UNSIGNED_BYTE, rgb_data);
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGB, GL_UNSIGNED_BYTE, rgb_data);
    }
    has_video_frame = true;
}

void ShaderRenderer::upload_thumbnail_frame(const uint8_t* rgb_data, int width, int height) {
    if (!rgb_data || width <= 0 || height <= 0) return;

    if (thumbnail_texture == 0) {
        glGenTextures(1, &thumbnail_texture);
        glBindTexture(GL_TEXTURE_2D, thumbnail_texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }

    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glBindTexture(GL_TEXTURE_2D, thumbnail_texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, width, height, 0, GL_RGB, GL_UNSIGNED_BYTE, rgb_data);

    thumbnail_width = width;
    thumbnail_height = height;
    has_thumbnail_texture = true;
}

void ShaderRenderer::render(int window_width, int window_height, bool menu_bar_visible) {
    glViewport(0, 0, window_width, window_height);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    if (!has_video_frame || current_width <= 0 || current_height <= 0) {
        return;
    }

    float menu_h = menu_bar_visible ? kMenuBarHeight : 0.0f;
    int video_viewport_h = std::max(1, window_height - static_cast<int>(menu_h));
    glViewport(0, 0, window_width, video_viewport_h);

    glUseProgram(shader_program);

    float scale_x = 1.0f;
    float scale_y = 1.0f;

    float avail_w = static_cast<float>(window_width);
    float avail_h = static_cast<float>(video_viewport_h);

    if (current_width > 0 && current_height > 0 && avail_w > 0.0f && avail_h > 0.0f) {
        if (render_mode == RenderMode::FIT) {
            float target_aspect = static_cast<float>(current_width) / current_height;
            if (aspect_ratio_mode == AspectRatioMode::RATIO_16_9) {
                target_aspect = 16.0f / 9.0f;
            } else if (aspect_ratio_mode == AspectRatioMode::RATIO_4_3) {
                target_aspect = 4.0f / 3.0f;
            } else if (aspect_ratio_mode == AspectRatioMode::RATIO_21_9) {
                target_aspect = 21.0f / 9.0f;
            } else if (aspect_ratio_mode == AspectRatioMode::RATIO_1_1) {
                target_aspect = 1.0f;
            } else if (aspect_ratio_mode == AspectRatioMode::RATIO_FILL) {
                target_aspect = avail_w / avail_h;
            }

            float window_aspect = avail_w / avail_h;
            if (target_aspect > window_aspect) {
                scale_x = 1.0f;
                scale_y = window_aspect / target_aspect;
            } else {
                scale_x = target_aspect / window_aspect;
                scale_y = 1.0f;
            }
        } else if (render_mode == RenderMode::PIXEL_PERFECT) {
            scale_x = static_cast<float>(current_width) / avail_w;
            scale_y = static_cast<float>(current_height) / avail_h;
        } else if (render_mode == RenderMode::STRETCH) {
            scale_x = 1.0f;
            scale_y = 1.0f;
        }
    }

    glUniform2f(loc_vid_scale, scale_x, scale_y);
    glUniform1f(loc_vid_zoom, zoom_scale);
    glUniform2f(loc_vid_pan, pan_offset_x, pan_offset_y);
    glUniform1i(loc_vid_format_mode, format_mode);
    glUniform1i(loc_vid_enable_hdr, hdr_enabled ? 1 : 0);
    glUniform1i(loc_vid_enable_sharpness, sharpness_enabled ? 1 : 0);
    glUniform1f(loc_vid_sharpness_strength, sharpness_strength);
    glUniform2f(loc_vid_tex_size, static_cast<float>(current_width), static_cast<float>(current_height));
    glUniform1f(loc_vid_brightness, brightness);
    glUniform1f(loc_vid_contrast, contrast);
    glUniform1f(loc_vid_saturation, saturation);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, y_texture);
    glUniform1i(loc_vid_tex_y, 0);

    if (format_mode == 0 || format_mode == 3) {
        // YUV420P / YUV420P10 (Planar YUV)
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, u_texture);
        glUniform1i(loc_vid_tex_u, 1);

        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, v_texture);
        glUniform1i(loc_vid_tex_v, 2);
    } else if (format_mode == 1) {
        // NV12 / P010
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, uv_texture);
        glUniform1i(loc_vid_tex_uv, 1);
    }

    glBindVertexArray(vao);
    glDrawArrays(GL_TRIANGLES, 0, 6);

    // Restore full window viewport so UI elements (menu bar, OSD, subtitles) render cleanly across entire window
    glViewport(0, 0, window_width, window_height);
}

void ShaderRenderer::draw_ui_rect(float x, float y, float w, float h, float r, float g, float b, float a, float ui_alpha, int win_w, int win_h) {
    if (ui_alpha <= 0.001f || !ui_shader_program || w <= 0.0f || h <= 0.0f) return;
    float vertices[] = {
        x,     y,     0.0f, 0.0f,
        x,     y + h, 0.0f, 1.0f,
        x + w, y + h, 1.0f, 1.0f,

        x,     y,     0.0f, 0.0f,
        x + w, y + h, 1.0f, 1.0f,
        x + w, y,     1.0f, 0.0f
    };

    glUseProgram(ui_shader_program);
    glUniform2f(loc_ui_screen_size, static_cast<float>(win_w), static_cast<float>(win_h));
    glUniform1i(loc_ui_use_tex, 0);
    glUniform1i(loc_ui_is_circle, 0);
    glUniform1i(loc_ui_is_ring, 0);
    glUniform1i(loc_ui_is_radial_glow, 0);
    glUniform1i(loc_ui_is_rounded_rect, 0);
    glUniform4f(loc_ui_color, r, g, b, a);
    glUniform1f(loc_ui_alpha, ui_alpha);

    glBindVertexArray(ui_vao);
    glBindBuffer(GL_ARRAY_BUFFER, ui_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_DYNAMIC_DRAW);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDisable(GL_BLEND);
}

void ShaderRenderer::draw_ui_rounded_rect(float x, float y, float w, float h, float radius, float r, float g, float b, float a, float ui_alpha, int win_w, int win_h) {
    if (ui_alpha <= 0.001f || !ui_shader_program || w <= 0.0f || h <= 0.0f) return;
    float vertices[] = {
        x,     y,     0.0f, 0.0f,
        x,     y + h, 0.0f, 1.0f,
        x + w, y + h, 1.0f, 1.0f,

        x,     y,     0.0f, 0.0f,
        x + w, y + h, 1.0f, 1.0f,
        x + w, y,     1.0f, 0.0f
    };

    glUseProgram(ui_shader_program);
    glUniform2f(loc_ui_screen_size, static_cast<float>(win_w), static_cast<float>(win_h));
    glUniform1i(loc_ui_use_tex, 0);
    glUniform1i(loc_ui_is_circle, 0);
    glUniform1i(loc_ui_is_ring, 0);
    glUniform1i(loc_ui_is_radial_glow, 0);
    glUniform1i(loc_ui_is_rounded_rect, 1);
    glUniform2f(loc_ui_rect_size, w, h);
    glUniform1f(loc_ui_radius, radius);
    glUniform4f(loc_ui_color, r, g, b, a);
    glUniform1f(loc_ui_alpha, ui_alpha);

    glBindVertexArray(ui_vao);
    glBindBuffer(GL_ARRAY_BUFFER, ui_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_DYNAMIC_DRAW);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDisable(GL_BLEND);
}

void ShaderRenderer::draw_ui_circle(float cx, float cy, float radius, float r, float g, float b, float a, float ui_alpha, int win_w, int win_h) {
    if (ui_alpha <= 0.001f || !ui_shader_program || radius <= 0.0f) return;
    float x = cx - radius;
    float y = cy - radius;
    float w = radius * 2.0f;
    float h = radius * 2.0f;

    float vertices[] = {
        x,     y,     0.0f, 0.0f,
        x,     y + h, 0.0f, 1.0f,
        x + w, y + h, 1.0f, 1.0f,

        x,     y,     0.0f, 0.0f,
        x + w, y + h, 1.0f, 1.0f,
        x + w, y,     1.0f, 0.0f
    };

    glUseProgram(ui_shader_program);
    glUniform2f(loc_ui_screen_size, static_cast<float>(win_w), static_cast<float>(win_h));
    glUniform1i(loc_ui_use_tex, 0);
    glUniform1i(loc_ui_is_circle, 1);
    glUniform1i(loc_ui_is_ring, 0);
    glUniform1i(loc_ui_is_radial_glow, 0);
    glUniform1i(loc_ui_is_rounded_rect, 0);
    glUniform4f(loc_ui_color, r, g, b, a);
    glUniform1f(loc_ui_alpha, ui_alpha);

    glBindVertexArray(ui_vao);
    glBindBuffer(GL_ARRAY_BUFFER, ui_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_DYNAMIC_DRAW);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDisable(GL_BLEND);
}

void ShaderRenderer::draw_ui_ring(float cx, float cy, float radius, float thickness, float r, float g, float b, float a, float ui_alpha, int win_w, int win_h) {
    if (ui_alpha <= 0.001f || !ui_shader_program || radius <= 0.0f) return;
    float outer = radius + thickness * 0.5f + 2.0f;
    float x = cx - outer;
    float y = cy - outer;
    float sz = outer * 2.0f;
    float vertices[] = {
        x,      y,      0.0f, 0.0f,
        x,      y + sz, 0.0f, 1.0f,
        x + sz, y + sz, 1.0f, 1.0f,

        x,      y,      0.0f, 0.0f,
        x + sz, y + sz, 1.0f, 1.0f,
        x + sz, y,      1.0f, 0.0f
    };

    glUseProgram(ui_shader_program);
    glUniform2f(loc_ui_screen_size, static_cast<float>(win_w), static_cast<float>(win_h));
    glUniform1i(loc_ui_use_tex, 0);
    glUniform1i(loc_ui_is_circle, 0);
    glUniform1i(loc_ui_is_rounded_rect, 0);
    glUniform1i(loc_ui_is_radial_glow, 0);
    glUniform1i(loc_ui_is_ring, 1);
    glUniform2f(loc_ui_rect_size, sz, sz);
    glUniform1f(loc_ui_ring_thickness, thickness);
    glUniform4f(loc_ui_color, r, g, b, a);
    glUniform1f(loc_ui_alpha, ui_alpha);

    glBindVertexArray(ui_vao);
    glBindBuffer(GL_ARRAY_BUFFER, ui_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_DYNAMIC_DRAW);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDisable(GL_BLEND);
    glUniform1i(loc_ui_is_ring, 0);
}

void ShaderRenderer::draw_ui_radial_glow(float cx, float cy, float radius, float falloff, float r, float g, float b, float a, float ui_alpha, int win_w, int win_h) {
    if (ui_alpha <= 0.001f || !ui_shader_program || radius <= 0.0f) return;
    float x = cx - radius;
    float y = cy - radius;
    float sz = radius * 2.0f;
    float vertices[] = {
        x,      y,      0.0f, 0.0f,
        x,      y + sz, 0.0f, 1.0f,
        x + sz, y + sz, 1.0f, 1.0f,

        x,      y,      0.0f, 0.0f,
        x + sz, y + sz, 1.0f, 1.0f,
        x + sz, y,      1.0f, 0.0f
    };

    glUseProgram(ui_shader_program);
    glUniform2f(loc_ui_screen_size, static_cast<float>(win_w), static_cast<float>(win_h));
    glUniform1i(loc_ui_use_tex, 0);
    glUniform1i(loc_ui_is_circle, 0);
    glUniform1i(loc_ui_is_rounded_rect, 0);
    glUniform1i(loc_ui_is_ring, 0);
    glUniform1i(loc_ui_is_radial_glow, 1);
    glUniform1f(loc_ui_glow_falloff, falloff);
    glUniform4f(loc_ui_color, r, g, b, a);
    glUniform1f(loc_ui_alpha, ui_alpha);

    glBindVertexArray(ui_vao);
    glBindBuffer(GL_ARRAY_BUFFER, ui_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_DYNAMIC_DRAW);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDisable(GL_BLEND);
    glUniform1i(loc_ui_is_radial_glow, 0);
}

void ShaderRenderer::draw_ui_icon(GLuint tex, float x, float y, float w, float h, float r, float g, float b, float a, float ui_alpha, int win_w, int win_h) {
    if (ui_alpha <= 0.001f || !ui_shader_program || !tex || w <= 0.0f || h <= 0.0f) return;
    float vertices[] = {
        x,     y,     0.0f, 0.0f,
        x,     y + h, 0.0f, 1.0f,
        x + w, y + h, 1.0f, 1.0f,

        x,     y,     0.0f, 0.0f,
        x + w, y + h, 1.0f, 1.0f,
        x + w, y,     1.0f, 0.0f
    };

    glUseProgram(ui_shader_program);
    glUniform2f(loc_ui_screen_size, static_cast<float>(win_w), static_cast<float>(win_h));
    glUniform1i(loc_ui_use_tex, 1);
    glUniform1i(loc_ui_is_circle, 0);
    glUniform1i(loc_ui_is_ring, 0);
    glUniform1i(loc_ui_is_radial_glow, 0);
    glUniform1i(loc_ui_is_rounded_rect, 0);
    glUniform4f(loc_ui_color, r, g, b, a);
    glUniform1f(loc_ui_alpha, ui_alpha);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glUniform1i(loc_ui_tex, 0);

    glBindVertexArray(ui_vao);
    glBindBuffer(GL_ARRAY_BUFFER, ui_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_DYNAMIC_DRAW);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDisable(GL_BLEND);
}

void ShaderRenderer::draw_ui_rounded_icon(GLuint tex, float x, float y, float w, float h, float radius, float r, float g, float b, float a, float ui_alpha, int win_w, int win_h) {
    if (ui_alpha <= 0.001f || !ui_shader_program || !tex || w <= 0.0f || h <= 0.0f) return;
    float vertices[] = {
        x,     y,     0.0f, 0.0f,
        x,     y + h, 0.0f, 1.0f,
        x + w, y + h, 1.0f, 1.0f,

        x,     y,     0.0f, 0.0f,
        x + w, y + h, 1.0f, 1.0f,
        x + w, y,     1.0f, 0.0f
    };

    glUseProgram(ui_shader_program);
    glUniform2f(loc_ui_screen_size, static_cast<float>(win_w), static_cast<float>(win_h));
    glUniform1i(loc_ui_use_tex, 1);
    glUniform1i(loc_ui_is_circle, 0);
    glUniform1i(loc_ui_is_ring, 0);
    glUniform1i(loc_ui_is_radial_glow, 0);
    glUniform1i(loc_ui_is_rounded_rect, 1);
    glUniform2f(loc_ui_rect_size, w, h);
    glUniform1f(loc_ui_radius, radius);
    glUniform4f(loc_ui_color, r, g, b, a);
    glUniform1f(loc_ui_alpha, ui_alpha);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glUniform1i(loc_ui_tex, 0);

    glBindVertexArray(ui_vao);
    glBindBuffer(GL_ARRAY_BUFFER, ui_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_DYNAMIC_DRAW);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDisable(GL_BLEND);
}

bool ShaderRenderer::init_font_engine() {
    if (font_initialized) return true;

    FT_Library ft = nullptr;
    if (FT_Init_FreeType(&ft)) {
        std::cerr << "[VMP Font] Failed to initialize FreeType library!" << std::endl;
        return false;
    }
    ft_library = ft;

    FT_Face face = nullptr;
    // Prefer native system desktop UI font (DejaVu Sans, Liberation, Ubuntu) for authentic crisp desktop typography
    const char* preferred_system_fonts[] = {
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/truetype/ubuntu/Ubuntu-R.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf"
    };
    for (const char* path : preferred_system_fonts) {
        if (FT_New_Face(ft, path, 0, &face) == 0) {
            ft_face = face;
            FT_Select_Charmap(face, FT_ENCODING_UNICODE);
            break;
        }
    }

    // Fallback to embedded Google Sans font if system font is not available
    if (!ft_face) {
        FT_Error err = FT_New_Memory_Face(ft, EMBEDDED_FONT_GOOGLE_SANS, EMBEDDED_FONT_SIZE, 0, &face);
        if (err) {
            std::cerr << "[VMP Font] Failed to load embedded Google Sans font, error: " << err << std::endl;
        } else {
            ft_face = face;
            FT_Select_Charmap(face, FT_ENCODING_UNICODE);
        }
    }

    const char* fallback_paths[] = {
        "/usr/share/fonts/truetype/noto/NotoSansArabic-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/truetype/freefont/FreeSans.ttf"
    };
#ifdef _WIN32
    wchar_t win_dir_buf[MAX_PATH] = {0};
    UINT win_dir_len = GetWindowsDirectoryW(win_dir_buf, MAX_PATH);
    std::filesystem::path fonts_dir = (win_dir_len > 0 && win_dir_len < MAX_PATH)
        ? (std::filesystem::path(std::wstring(win_dir_buf, win_dir_len)) / L"Fonts")
        : std::filesystem::path(L"C:\\Windows\\Fonts");
    const std::wstring win_fallbacks[] = {
        L"segoeui.ttf",
        L"tahoma.ttf",
        L"arial.ttf",
        L"arabtype.ttf"
    };
    for (const auto& fname : win_fallbacks) {
        std::filesystem::path fpath = fonts_dir / fname;
        std::ifstream fstream(fpath, std::ios::binary | std::ios::ate);
        if (!fstream.is_open()) continue;
        std::streamsize fsize = fstream.tellg();
        if (fsize <= 0 || fsize > 64 * 1024 * 1024) continue;
        fstream.seekg(0, std::ios::beg);
        fallback_font_data.resize(static_cast<size_t>(fsize));
        if (!fstream.read(reinterpret_cast<char*>(fallback_font_data.data()), fsize)) {
            fallback_font_data.clear();
            continue;
        }
        FT_Face fb = nullptr;
        if (FT_New_Memory_Face(ft, fallback_font_data.data(), static_cast<FT_Long>(fallback_font_data.size()), 0, &fb) == 0) {
            ft_fallback_face = fb;
            FT_Select_Charmap(fb, FT_ENCODING_UNICODE);
            break;
        }
        fallback_font_data.clear();
    }
    (void)fallback_paths;
#elif defined(__APPLE__)
    const char* mac_fallbacks[] = {
        "/System/Library/Fonts/Supplemental/Arial Unicode.ttf",
        "/Library/Fonts/Arial Unicode.ttf",
        "/System/Library/Fonts/GeezaPro.ttc",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "/System/Library/Fonts/Helvetica.ttc"
    };
    for (const char* path : mac_fallbacks) {
        FT_Face fb = nullptr;
        if (FT_New_Face(ft, path, 0, &fb) == 0) {
            ft_fallback_face = fb;
            FT_Select_Charmap(fb, FT_ENCODING_UNICODE);
            break;
        }
    }
    (void)fallback_paths;
#else
    for (const char* path : fallback_paths) {
        FT_Face fb = nullptr;
        if (FT_New_Face(ft, path, 0, &fb) == 0) {
            ft_fallback_face = fb;
            FT_Select_Charmap(fb, FT_ENCODING_UNICODE);
            break;
        }
    }
#endif

    font_initialized = (ft_face != nullptr || ft_fallback_face != nullptr);
    return font_initialized;
}

void ShaderRenderer::cleanup_font_engine() {
    for (auto& pair : glyph_cache) {
        if (pair.second.texture) {
            glDeleteTextures(1, &pair.second.texture);
        }
    }
    glyph_cache.clear();

    if (ft_face) {
        FT_Done_Face(static_cast<FT_Face>(ft_face));
        ft_face = nullptr;
    }
    if (ft_fallback_face) {
        FT_Done_Face(static_cast<FT_Face>(ft_fallback_face));
        ft_fallback_face = nullptr;
    }
#ifdef _WIN32
    fallback_font_data.clear();
    fallback_font_data.shrink_to_fit();
#endif
    if (ft_library) {
        FT_Done_FreeType(static_cast<FT_Library>(ft_library));
        ft_library = nullptr;
    }
    font_initialized = false;
}

static std::vector<uint32_t> process_text_to_codepoints(const std::string& text) {
    std::vector<uint32_t> result;
    if (text.empty()) return result;

    bool has_non_ascii = false;
    for (char c : text) {
        if (static_cast<unsigned char>(c) >= 128) {
            has_non_ascii = true;
            break;
        }
    }

    if (!has_non_ascii) {
        result.reserve(text.size());
        for (char c : text) {
            result.push_back(static_cast<unsigned char>(c));
        }
        return result;
    }

    std::vector<FriBidiChar> unicode(text.size() * 2 + 16);
    FriBidiStrIndex len = fribidi_charset_to_unicode(FRIBIDI_CHAR_SET_UTF8, text.c_str(), text.length(), unicode.data());
    if (len <= 0) return result;

    std::vector<FriBidiCharType> bidi_types(len);
    fribidi_get_bidi_types(unicode.data(), len, bidi_types.data());

    std::vector<FriBidiBracketType> bracket_types(len);
    fribidi_get_bracket_types(unicode.data(), len, bidi_types.data(), bracket_types.data());

    FriBidiParType base_dir = FRIBIDI_PAR_ON;
    std::vector<FriBidiLevel> levels(len);
    FriBidiLevel lvl1 = fribidi_get_par_embedding_levels_ex(bidi_types.data(), bracket_types.data(), len, &base_dir, levels.data());
    (void)lvl1;

    std::vector<FriBidiJoiningType> jtypes(len);
    fribidi_get_joining_types(unicode.data(), len, jtypes.data());
    fribidi_join_arabic(bidi_types.data(), len, levels.data(), jtypes.data());
    fribidi_shape(FRIBIDI_FLAGS_DEFAULT | FRIBIDI_FLAGS_ARABIC, levels.data(), len, jtypes.data(), unicode.data());
    FriBidiLevel lvl2 = fribidi_reorder_line(FRIBIDI_FLAGS_DEFAULT, bidi_types.data(), len, 0, base_dir, levels.data(), unicode.data(), nullptr);
    (void)lvl2;

    result.assign(unicode.begin(), unicode.begin() + len);
    return result;
}

const ShaderRenderer::GlyphTexture* ShaderRenderer::get_glyph(uint32_t codepoint, int font_size) {
    if (!font_initialized && !init_font_engine()) return nullptr;

    uint64_t key = (static_cast<uint64_t>(font_size) << 32) | static_cast<uint64_t>(codepoint);
    auto it = glyph_cache.find(key);
    if (it != glyph_cache.end()) {
        return &it->second;
    }

    FT_Face face = static_cast<FT_Face>(ft_face);
    FT_Face fallback = static_cast<FT_Face>(ft_fallback_face);
    FT_Face selected_face = nullptr;

    FT_UInt glyph_idx = 0;
    if (face) {
        glyph_idx = FT_Get_Char_Index(face, codepoint);
        if (glyph_idx != 0) {
            selected_face = face;
        }
    }
    if (glyph_idx == 0 && fallback) {
        glyph_idx = FT_Get_Char_Index(fallback, codepoint);
        if (glyph_idx != 0) {
            selected_face = fallback;
        }
    }
    if (!selected_face) {
        selected_face = (face) ? face : fallback;
        if (!selected_face) return nullptr;
        glyph_idx = 0;
    }

    FT_Set_Pixel_Sizes(selected_face, 0, static_cast<FT_UInt>(font_size));
    if (FT_Load_Glyph(selected_face, glyph_idx, FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT)) {
        return nullptr;
    }

    FT_GlyphSlot slot = selected_face->glyph;
    GlyphTexture gt;
    gt.width = slot->bitmap.width;
    gt.height = slot->bitmap.rows;
    gt.bearing_x = slot->bitmap_left;
    gt.bearing_y = slot->bitmap_top;
    gt.advance = static_cast<float>(slot->advance.x >> 6);

    if (gt.width > 0 && gt.height > 0 && slot->bitmap.buffer) {
        std::vector<uint8_t> rgba(gt.width * gt.height * 4);
        for (int i = 0; i < gt.width * gt.height; ++i) {
            rgba[i * 4 + 0] = 255;
            rgba[i * 4 + 1] = 255;
            rgba[i * 4 + 2] = 255;
            rgba[i * 4 + 3] = slot->bitmap.buffer[i];
        }

        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glGenTextures(1, &gt.texture);
        glBindTexture(GL_TEXTURE_2D, gt.texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, gt.width, gt.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }

    auto inserted = glyph_cache.emplace(key, gt);
    return &inserted.first->second;
}

float ShaderRenderer::get_text_width(const std::string& text, float font_size) {
    if (text.empty()) return 0.0f;
    int sz = static_cast<int>(std::round(font_size));
    if (sz < 8) sz = 8;

    auto codepoints = process_text_to_codepoints(text);
    float total_w = 0.0f;
    for (uint32_t cp : codepoints) {
        const GlyphTexture* gt = get_glyph(cp, sz);
        if (gt) {
            total_w += gt->advance;
        } else {
            total_w += font_size * 0.5f;
        }
    }
    return total_w;
}

void ShaderRenderer::draw_ui_text(const std::string& text, float x, float y, float font_size, float r, float g, float b, float a, float ui_alpha, int win_w, int win_h) {
    if (text.empty() || ui_alpha <= 0.001f || !ui_shader_program) return;
    int sz = static_cast<int>(std::round(font_size));
    if (sz < 8) sz = 8;

    auto codepoints = process_text_to_codepoints(text);
    if (codepoints.empty()) return;

    float baseline_y = std::round(y + static_cast<float>(sz) * 0.82f);
    float cur_x = std::round(x);

    glUseProgram(ui_shader_program);
    glUniform2f(loc_ui_screen_size, static_cast<float>(win_w), static_cast<float>(win_h));
    glUniform1i(loc_ui_use_tex, 1);
    glUniform1i(loc_ui_is_circle, 0);
    glUniform1i(loc_ui_is_ring, 0);
    glUniform1i(loc_ui_is_radial_glow, 0);
    glUniform1i(loc_ui_is_rounded_rect, 0);
    glUniform4f(loc_ui_color, r, g, b, a);
    glUniform1f(loc_ui_alpha, ui_alpha);
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(loc_ui_tex, 0);

    glBindVertexArray(ui_vao);
    glBindBuffer(GL_ARRAY_BUFFER, ui_vbo);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    for (uint32_t cp : codepoints) {
        const GlyphTexture* gt = get_glyph(cp, sz);
        if (gt) {
            if (gt->texture && gt->width > 0 && gt->height > 0) {
                float gx = std::round(cur_x + static_cast<float>(gt->bearing_x));
                float gy = std::round(baseline_y - static_cast<float>(gt->bearing_y));
                float gw = static_cast<float>(gt->width);
                float gh = static_cast<float>(gt->height);

                float vertices[] = {
                    gx,      gy,      0.0f, 0.0f,
                    gx,      gy + gh, 0.0f, 1.0f,
                    gx + gw, gy + gh, 1.0f, 1.0f,

                    gx,      gy,      0.0f, 0.0f,
                    gx + gw, gy + gh, 1.0f, 1.0f,
                    gx + gw, gy,      1.0f, 0.0f
                };

                glBindTexture(GL_TEXTURE_2D, gt->texture);
                glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_DYNAMIC_DRAW);
                glDrawArrays(GL_TRIANGLES, 0, 6);
            }
            cur_x += gt->advance;
        } else {
            cur_x += std::round(static_cast<float>(sz) * 0.5f);
        }
    }

    glDisable(GL_BLEND);
}

void ShaderRenderer::draw_ui_string(const std::string& text, float x, float y, float char_w, float char_h, float r, float g, float b, float a, float ui_alpha, int win_w, int win_h) {
    (void)char_w;
    float font_sz = (char_h > 0.0f) ? char_h : 14.0f;
    draw_ui_text(text, x, y, font_sz, r, g, b, a, ui_alpha, win_w, win_h);
}

void ShaderRenderer::render_ui_overlay(int win_w, int win_h, double current_sec, double total_sec, 
                                       bool is_paused, bool is_fullscreen, float ui_alpha, double mouse_x, double mouse_y, 
                                       bool is_scrubbing, bool show_stats, const std::string& video_name, 
                                       const std::string& video_size, const std::string& video_date, 
                                       const std::string& video_resolution, const std::string& codec_name, 
                                       double fps, const std::string& hw_status, const std::string& active_subtitle,
                                       const std::string& osd_notification, bool show_back_btn,
                                       bool show_playlist_btn, bool is_playlist_open,
                                       bool show_quality_btn, const std::string& quality_label,
                                       bool is_quality_menu_open) {
    if (win_w <= 0 || win_h <= 0) return;
    glViewport(0, 0, win_w, win_h);

    // 0. Render OSD Notification Pill (always visible, does not fade with OSD)
    if (!osd_notification.empty()) {
        float note_font_sz = 14.0f;
        float note_y = is_fullscreen ? 16.0f : (kMenuBarHeight + 4.0f);
        float note_x = 68.0f; // Shifted right so it NEVER overlaps with the top-left back button

        float note_w = get_text_width(osd_notification, note_font_sz);

        float bg_padding = 12.0f;
        float note_h = note_font_sz + 8.0f;
        float pill_radius = note_h / 2.0f;
        
        // Translucent cyan tinted capsule background
        draw_ui_rounded_rect(note_x - bg_padding, note_y - 4.0f, note_w + bg_padding * 2.0f, note_h, 
                             pill_radius, 0.0f, 0.08f, 0.16f, 0.92f, 1.0f, win_w, win_h);

        draw_ui_text(osd_notification, note_x, note_y, note_font_sz, 
                     1.0f, 1.0f, 1.0f, 1.0f, 1.0f, win_w, win_h);
    }

    // 0.1. Render Subtitles (always visible, does not fade with OSD)
    if (!active_subtitle.empty()) {
        float sub_font_sz = 18.0f;
        float sub_text_w = get_text_width(active_subtitle, sub_font_sz);
        
        float sub_x = (win_w - sub_text_w) / 2.0f;
        float sub_y = win_h - 100.0f; // 100 pixels from the bottom of the window

        float bg_padding = 12.0f;
        float sub_h = sub_font_sz + 8.0f;
        draw_ui_rounded_rect(sub_x - bg_padding, sub_y - 4.0f, sub_text_w + bg_padding * 2.0f, sub_h, 
                             6.0f, 0.0f, 0.0f, 0.0f, 0.65f, 1.0f, win_w, win_h);

        draw_ui_text(active_subtitle, sub_x, sub_y, sub_font_sz, 
                     1.0f, 1.0f, 1.0f, 1.0f, 1.0f, win_w, win_h);
    }

    if (ui_alpha <= 0.005f && !show_stats) return;

    // 0.2. Render Top Navigation (Frameless Material Symbols BACK button & Info icon)
    {
        float back_btn_sz = 30.0f;
        float back_btn_x = 20.0f;
        float back_btn_y = is_fullscreen ? 16.0f : (kMenuBarHeight + 4.0f);

        if (show_back_btn) {
            bool back_hover = (mouse_x >= back_btn_x - 6.0f && mouse_x <= back_btn_x + back_btn_sz + 6.0f &&
                              mouse_y >= back_btn_y - 6.0f && mouse_y <= back_btn_y + back_btn_sz + 6.0f);

            float back_alpha = back_hover ? 1.0f : ui_alpha;
            if (back_alpha > 0.005f) {
                if (back_hover) {
                    draw_ui_icon(tex_icon_arrow_back, back_btn_x, back_btn_y, back_btn_sz, back_btn_sz, 0.0f, 0.85f, 1.0f, 1.0f, back_alpha, win_w, win_h);
                } else {
                    draw_ui_icon(tex_icon_arrow_back, back_btn_x, back_btn_y, back_btn_sz, back_btn_sz, 1.0f, 1.0f, 1.0f, 0.90f, back_alpha, win_w, win_h);
                }
            }
        }

        // Statistics / Info Icon (Top Right)
        float top_icon_sz = 24.0f;
        float stats_x = win_w - top_icon_sz - 20.0f;
        float stats_y = back_btn_y + (back_btn_sz - top_icon_sz) / 2.0f;
        bool stats_hover = (mouse_x >= stats_x - 6.0f && mouse_x <= stats_x + top_icon_sz + 6.0f &&
                            mouse_y >= stats_y - 6.0f && mouse_y <= stats_y + top_icon_sz + 6.0f);

        float stats_cur_alpha = (show_stats || stats_hover) ? 1.0f : ui_alpha;
        if (stats_cur_alpha > 0.005f) {
            if (show_stats || stats_hover) {
                draw_ui_icon(tex_icon_stats, stats_x, stats_y, top_icon_sz, top_icon_sz, 0.0f, 0.85f, 1.0f, 1.0f, stats_cur_alpha, win_w, win_h);
            } else {
                draw_ui_icon(tex_icon_stats, stats_x, stats_y, top_icon_sz, top_icon_sz, 1.0f, 1.0f, 1.0f, 0.85f, stats_cur_alpha, win_w, win_h);
            }
        }
    }

    bool has_hours = (total_sec >= 3600.0);

    if (ui_alpha > 0.005f) {
        float center_y = win_h - 40.0f;
        float icon_size = 26.0f;

        // 1. Bottom Control Bar Icons (Far Left: Replay 5s, Play/Pause, Forward 5s)
        float replay_x = 24.0f;
        float play_x = 62.0f;
        float forward_x = 100.0f;
        float icon_y = center_y - (icon_size / 2.0f);

        draw_ui_icon(tex_icon_replay5, replay_x, icon_y, icon_size, icon_size, 1.0f, 1.0f, 1.0f, 1.0f, ui_alpha, win_w, win_h);
        GLuint play_pause_tex = is_paused ? tex_icon_play : tex_icon_pause;
        draw_ui_icon(play_pause_tex, play_x, icon_y, icon_size, icon_size, 1.0f, 1.0f, 1.0f, 1.0f, ui_alpha, win_w, win_h);
        draw_ui_icon(tex_icon_forward5, forward_x, icon_y, icon_size, icon_size, 1.0f, 1.0f, 1.0f, 1.0f, ui_alpha, win_w, win_h);

        // 2. Time Display Badge (Next to Forward button)
        std::string full_time = fmt_time_short(current_sec, has_hours) + " / " + fmt_time_short(total_sec, has_hours);
        float time_x = forward_x + icon_size + 14.0f;
        float time_y = center_y - 7.0f;
        draw_ui_text(full_time, time_x, time_y, 14.0f, 0.9f, 0.95f, 1.0f, 0.95f, ui_alpha, win_w, win_h);

        // Calculate progress bar start AFTER time display and end BEFORE fullscreen button
        float time_text_w = get_text_width(full_time, 14.0f);
        float bar_x = time_x + time_text_w + 15.0f;
        float fs_x = win_w - 42.0f;
        float fs_y = center_y - (icon_size / 2.0f);
        float q_btn_w = 68.0f;
        float q_btn_h = 24.0f;
        float q_btn_x = fs_x - q_btn_w - 8.0f;
        float q_btn_y = center_y - (q_btn_h / 2.0f);

        float pl_btn_sz = 26.0f;
        float pl_btn_x = show_quality_btn ? (q_btn_x - pl_btn_sz - 10.0f) : (fs_x - pl_btn_sz - 12.0f);
        float pl_btn_y = fs_y;

        float right_limit = fs_x - 15.0f;
        if (show_quality_btn) right_limit = q_btn_x - 12.0f;
        if (show_playlist_btn) right_limit = pl_btn_x - 15.0f;
        float bar_w = right_limit - bar_x;
        float bar_y = center_y;

        bool is_hover = (mouse_x >= bar_x - 10.0f && mouse_x <= bar_x + bar_w + 10.0f &&
                        mouse_y >= bar_y - 20.0f && mouse_y <= bar_y + 20.0f);

        float bar_h = (is_hover || is_scrubbing) ? 8.0f : 5.0f;
        float bar_pos_y = bar_y - (bar_h / 2.0f);
        float track_radius = bar_h / 2.0f;

        // 3. Progress Bar Track (Capsule rounded ends)
        draw_ui_rounded_rect(bar_x, bar_pos_y, bar_w, bar_h, track_radius, 1.0f, 1.0f, 1.0f, 0.25f, ui_alpha, win_w, win_h);

        // 4. Progress Bar Fill (Vibrant Cyan / Electric Blue Capsule)
        double progress_ratio = (total_sec > 0.0) ? std::max(0.0, std::min(1.0, current_sec / total_sec)) : 0.0;
        float fill_w = static_cast<float>(bar_w * progress_ratio);
        if (fill_w > 0.0f) {
            float fill_radius = std::min(track_radius, fill_w / 2.0f);
            draw_ui_rounded_rect(bar_x, bar_pos_y, fill_w, bar_h, fill_radius, 0.0f, 0.85f, 1.0f, 0.95f, ui_alpha, win_w, win_h);
        }

        // 5. Playback Knob (Glowing Circular Handle)
        float knob_radius = (is_hover || is_scrubbing) ? 9.0f : 7.0f;
        float knob_cx = bar_x + fill_w;
        float knob_cy = bar_y;

        // Glowing outer halo circle
        draw_ui_circle(knob_cx, knob_cy, knob_radius + 4.0f, 0.0f, 0.85f, 1.0f, 0.35f, ui_alpha, win_w, win_h);
        // Solid white circle handle
        draw_ui_circle(knob_cx, knob_cy, knob_radius, 1.0f, 1.0f, 1.0f, 1.0f, ui_alpha, win_w, win_h);
        // Inner vibrant cyan dot
        draw_ui_circle(knob_cx, knob_cy, knob_radius * 0.45f, 0.0f, 0.85f, 1.0f, 1.0f, ui_alpha, win_w, win_h);

        // 7. Hover Guide & Timestamp Tooltip Box (with optional Video Thumbnail Preview)
        if ((is_hover || is_scrubbing) && total_sec > 0.0) {
            double hover_ratio = std::max(0.0, std::min(1.0, (mouse_x - bar_x) / bar_w));
            double hover_sec = hover_ratio * total_sec;
            float h_x = bar_x + static_cast<float>(bar_w * hover_ratio);

            // Hover Vertical Guide line
            draw_ui_rect(h_x - 1.0f, bar_pos_y - 4.0f, 2.0f, bar_h + 8.0f, 1.0f, 1.0f, 1.0f, 0.5f, ui_alpha, win_w, win_h);

            std::string time_tip = fmt_time_short(hover_sec, has_hours);
            float pill_w = has_hours ? 84.0f : 64.0f;
            float pill_h = 24.0f;
            float pill_rad = pill_h / 2.0f;

            if (has_thumbnail_texture && thumbnail_texture != 0) {
                float tw = 160.0f;
                float th = 90.0f;
                float tx = std::max(bar_x, std::min(bar_x + bar_w - tw, h_x - (tw / 2.0f)));
                float ty = bar_pos_y - (th + 38.0f);

                // Semi-translucent dark background with uniform rounded border
                draw_ui_rounded_rect(tx - 3.0f, ty - 3.0f, tw + 6.0f, th + 6.0f, 6.0f, 0.0f, 0.85f, 1.0f, 0.30f, ui_alpha, win_w, win_h);
                draw_ui_rounded_rect(tx - 2.0f, ty - 2.0f, tw + 4.0f, th + 4.0f, 5.0f, 0.03f, 0.06f, 0.12f, 0.95f, ui_alpha, win_w, win_h);

                // Thumbnail Image
                draw_ui_icon(thumbnail_texture, tx, ty, tw, th, 1.0f, 1.0f, 1.0f, 1.0f, ui_alpha, win_w, win_h);

                // Hover timestamp capsule below thumbnail image
                float pill_x = tx + (tw - pill_w) / 2.0f;
                float pill_y = ty + th + 4.0f;

                draw_ui_rounded_rect(pill_x, pill_y, pill_w, pill_h, pill_rad, 0.05f, 0.08f, 0.16f, 0.95f, ui_alpha, win_w, win_h);
                draw_ui_string(time_tip, pill_x + 8.0f, pill_y + 4.0f, 11.0f, 14.0f, 1.0f, 1.0f, 1.0f, 1.0f, ui_alpha, win_w, win_h);
            } else {
                // Standard floating timestamp tooltip capsule
                float pill_x = std::max(bar_x, std::min(bar_x + bar_w - pill_w, h_x - (pill_w / 2.0f)));
                float pill_y = bar_pos_y - 42.0f;

                draw_ui_rounded_rect(pill_x, pill_y, pill_w, pill_h, pill_rad, 0.05f, 0.08f, 0.16f, 0.95f, ui_alpha, win_w, win_h);
                draw_ui_string(time_tip, pill_x + 8.0f, pill_y + 4.0f, 11.0f, 14.0f, 1.0f, 1.0f, 1.0f, 1.0f, ui_alpha, win_w, win_h);
            }
        }

        // 8. Fullscreen Icon (Bottom Right)
        GLuint fs_tex = is_fullscreen ? tex_icon_fullscreen_exit : tex_icon_fullscreen;
        bool fs_hover = (mouse_x >= fs_x - 6.0f && mouse_x <= fs_x + icon_size + 6.0f &&
                         mouse_y >= fs_y - 6.0f && mouse_y <= fs_y + icon_size + 6.0f);
        if (fs_hover) {
            draw_ui_icon(fs_tex, fs_x, fs_y, icon_size, icon_size, 0.0f, 0.85f, 1.0f, 1.0f, ui_alpha, win_w, win_h);
        } else {
            draw_ui_icon(fs_tex, fs_x, fs_y, icon_size, icon_size, 1.0f, 1.0f, 1.0f, 1.0f, ui_alpha, win_w, win_h);
        }

        // 9. Playlist Button (Next to Fullscreen)
        if (show_playlist_btn) {
            bool pl_hover = (mouse_x >= pl_btn_x - 6.0f && mouse_x <= pl_btn_x + pl_btn_sz + 6.0f &&
                             mouse_y >= pl_btn_y - 6.0f && mouse_y <= pl_btn_y + pl_btn_sz + 6.0f);
            if (is_playlist_open || pl_hover) {
                draw_ui_rounded_rect(pl_btn_x - 3.0f, pl_btn_y - 3.0f, pl_btn_sz + 6.0f, pl_btn_sz + 6.0f, 6.0f, 0.0f, 0.80f, 1.0f, 0.25f, ui_alpha, win_w, win_h);
                draw_ui_rounded_rect(pl_btn_x + 3.0f, pl_btn_y + 6.0f, 15.0f, 2.5f, 1.25f, 0.0f, 0.85f, 1.0f, 1.0f, ui_alpha, win_w, win_h);
                draw_ui_rounded_rect(pl_btn_x + 3.0f, pl_btn_y + 12.0f, 12.0f, 2.5f, 1.25f, 0.0f, 0.85f, 1.0f, 1.0f, ui_alpha, win_w, win_h);
                draw_ui_rounded_rect(pl_btn_x + 3.0f, pl_btn_y + 18.0f, 9.0f, 2.5f, 1.25f, 0.0f, 0.85f, 1.0f, 1.0f, ui_alpha, win_w, win_h);
                draw_ui_circle(pl_btn_x + 20.0f, pl_btn_y + 15.0f, 3.0f, 0.0f, 0.85f, 1.0f, 1.0f, ui_alpha, win_w, win_h);
            } else {
                draw_ui_rounded_rect(pl_btn_x + 3.0f, pl_btn_y + 6.0f, 15.0f, 2.5f, 1.25f, 0.95f, 0.96f, 0.98f, 0.90f, ui_alpha, win_w, win_h);
                draw_ui_rounded_rect(pl_btn_x + 3.0f, pl_btn_y + 12.0f, 12.0f, 2.5f, 1.25f, 0.95f, 0.96f, 0.98f, 0.90f, ui_alpha, win_w, win_h);
                draw_ui_rounded_rect(pl_btn_x + 3.0f, pl_btn_y + 18.0f, 9.0f, 2.5f, 1.25f, 0.95f, 0.96f, 0.98f, 0.90f, ui_alpha, win_w, win_h);
                draw_ui_circle(pl_btn_x + 20.0f, pl_btn_y + 15.0f, 2.5f, 0.95f, 0.96f, 0.98f, 0.90f, ui_alpha, win_w, win_h);
            }
        }

        // 9.5 Video Quality Button (Directly next to Fullscreen)
        if (show_quality_btn) {
            bool q_hover = (mouse_x >= q_btn_x - 4.0f && mouse_x <= q_btn_x + q_btn_w + 4.0f &&
                            mouse_y >= q_btn_y - 4.0f && mouse_y <= q_btn_y + q_btn_h + 4.0f);

            if (is_quality_menu_open || q_hover) {
                draw_ui_rounded_rect(q_btn_x - 2.0f, q_btn_y - 2.0f, q_btn_w + 4.0f, q_btn_h + 4.0f, 6.0f,
                                     0.0f, 0.85f, 1.0f, 0.35f, ui_alpha, win_w, win_h);
                draw_ui_rounded_rect(q_btn_x, q_btn_y, q_btn_w, q_btn_h, 5.0f,
                                     0.04f, 0.12f, 0.22f, 0.95f, ui_alpha, win_w, win_h);
            } else {
                draw_ui_rounded_rect(q_btn_x, q_btn_y, q_btn_w, q_btn_h, 5.0f,
                                     1.0f, 1.0f, 1.0f, 0.20f, ui_alpha, win_w, win_h);
                draw_ui_rounded_rect(q_btn_x + 1.0f, q_btn_y + 1.0f, q_btn_w - 2.0f, q_btn_h - 2.0f, 4.0f,
                                     0.05f, 0.08f, 0.14f, 0.85f, ui_alpha, win_w, win_h);
            }

            std::string badge_text = quality_label.empty() ? "HD" : quality_label;
            float font_sz = 11.5f;
            float text_w = get_text_width(badge_text, font_sz);
            float text_x = q_btn_x + (q_btn_w - text_w) / 2.0f;
            float text_y = q_btn_y + 5.0f;
            if (is_quality_menu_open || q_hover) {
                draw_ui_text(badge_text, text_x, text_y, font_sz, 0.0f, 0.88f, 1.0f, 1.0f, ui_alpha, win_w, win_h);
            } else {
                draw_ui_text(badge_text, text_x, text_y, font_sz, 0.92f, 0.95f, 0.98f, 0.95f, ui_alpha, win_w, win_h);
            }
        }

        // 10. Center Screen Pause Badge Overlay
        if (is_paused) {
            float center_sz = 48.0f;
            float center_x = (win_w - center_sz) / 2.0f;
            float center_y_screen = (win_h - center_sz) / 2.0f;
            draw_ui_icon(tex_icon_pause, center_x, center_y_screen, center_sz, center_sz, 1.0f, 1.0f, 1.0f, 0.95f, ui_alpha, win_w, win_h);
        }
    }

    // 11. Statistics Info Popup Window (Top Right below details/stats icon)
    if (show_stats) {
        float pop_alpha = 1.0f;
        float pop_w = 420.0f;
        float pop_h = 240.0f;
        float pop_x = std::max(20.0f, win_w - pop_w - 20.0f);
        float pop_y = (is_fullscreen ? 16.0f : (kMenuBarHeight + 4.0f)) + 34.0f + 10.0f;

        // Dark translucent rounded card fill
        draw_ui_rounded_rect(pop_x, pop_y, pop_w, pop_h, 20.0f, 0.04f, 0.07f, 0.14f, 0.94f, pop_alpha, win_w, win_h);

        // Text content
        float text_x = pop_x + 15.0f;
        float text_y = pop_y + 15.0f;
        float line_h = 18.0f;

        draw_ui_string("VIDEO TELEMETRY & STATS", text_x, text_y, 11.0f, 14.0f, 0.0f, 0.85f, 1.0f, 1.0f, pop_alpha, win_w, win_h);
        text_y += line_h + 5.0f;

        draw_ui_string("File: " + video_name, text_x, text_y, 10.0f, 13.0f, 1.0f, 1.0f, 1.0f, 0.9f, pop_alpha, win_w, win_h); text_y += line_h;
        draw_ui_string("Size: " + video_size, text_x, text_y, 10.0f, 13.0f, 1.0f, 1.0f, 1.0f, 0.9f, pop_alpha, win_w, win_h); text_y += line_h;
        draw_ui_string("Date: " + video_date, text_x, text_y, 10.0f, 13.0f, 1.0f, 1.0f, 1.0f, 0.9f, pop_alpha, win_w, win_h); text_y += line_h;
        draw_ui_string("Resolution: " + video_resolution, text_x, text_y, 10.0f, 13.0f, 1.0f, 1.0f, 1.0f, 0.9f, pop_alpha, win_w, win_h); text_y += line_h;
        draw_ui_string("Codec: " + codec_name, text_x, text_y, 10.0f, 13.0f, 1.0f, 1.0f, 1.0f, 0.9f, pop_alpha, win_w, win_h); text_y += line_h;
        draw_ui_string("FPS: " + std::to_string(static_cast<int>(fps)), text_x, text_y, 10.0f, 13.0f, 1.0f, 1.0f, 1.0f, 0.9f, pop_alpha, win_w, win_h); text_y += line_h;
        draw_ui_string("HW Accel: " + hw_status, text_x, text_y, 10.0f, 13.0f, 1.0f, 1.0f, 1.0f, 0.9f, pop_alpha, win_w, win_h); text_y += line_h;
        std::string cas_str = sharpness_enabled ? "ENABLED (0.65)" : "DISABLED";
        draw_ui_string("CAS Clarity: " + cas_str, text_x, text_y, 10.0f, 13.0f, 1.0f, 1.0f, 1.0f, 0.9f, pop_alpha, win_w, win_h); text_y += line_h;
        draw_ui_string("Aspect Ratio: " + get_aspect_ratio_name(), text_x, text_y, 10.0f, 13.0f, 1.0f, 1.0f, 1.0f, 0.9f, pop_alpha, win_w, win_h); text_y += line_h;
        
        std::string time_str = fmt_time_short(current_sec, has_hours) + " / " + fmt_time_short(total_sec, has_hours);
        draw_ui_string("Playback: " + time_str, text_x, text_y, 10.0f, 13.0f, 1.0f, 1.0f, 1.0f, 0.9f, pop_alpha, win_w, win_h);
    }
}

bool ShaderRenderer::save_framebuffer_screenshot(int width, int height, const std::string& filepath) {
    if (width <= 0 || height <= 0) return false;

    int row_stride = ((width * 3 + 3) / 4) * 4; // 4-byte aligned stride for BMP
    std::vector<uint8_t> pixels(row_stride * height, 0);

    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, width, height, GL_BGR, GL_UNSIGNED_BYTE, pixels.data());

#ifdef _WIN32
    std::filesystem::path out_path;
    {
        int wlen = MultiByteToWideChar(CP_UTF8, 0, filepath.c_str(), static_cast<int>(filepath.size()), nullptr, 0);
        if (wlen > 0) {
            std::wstring ws(wlen, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, filepath.c_str(), static_cast<int>(filepath.size()), &ws[0], wlen);
            out_path = std::filesystem::path(ws);
        } else {
            out_path = std::filesystem::path(filepath);
        }
    }
    std::ofstream out(out_path, std::ios::binary);
#else
    std::ofstream out(filepath, std::ios::binary);
#endif
    if (!out.is_open()) return false;

    // BMP File Header (14 bytes)
    uint32_t file_size = 54 + static_cast<uint32_t>(pixels.size());
    uint32_t data_offset = 54;
    uint8_t file_header[14] = {
        'B', 'M',
        static_cast<uint8_t>(file_size & 0xFF), static_cast<uint8_t>((file_size >> 8) & 0xFF),
        static_cast<uint8_t>((file_size >> 16) & 0xFF), static_cast<uint8_t>((file_size >> 24) & 0xFF),
        0, 0, 0, 0,
        static_cast<uint8_t>(data_offset & 0xFF), static_cast<uint8_t>((data_offset >> 8) & 0xFF),
        static_cast<uint8_t>((data_offset >> 16) & 0xFF), static_cast<uint8_t>((data_offset >> 24) & 0xFF)
    };

    // DIB Header (40 bytes)
    uint32_t dib_size = 40;
    uint16_t planes = 1;
    uint16_t bpp = 24;
    uint32_t img_size = static_cast<uint32_t>(pixels.size());
    uint8_t dib_header[40] = {
        static_cast<uint8_t>(dib_size & 0xFF), static_cast<uint8_t>((dib_size >> 8) & 0xFF),
        static_cast<uint8_t>((dib_size >> 16) & 0xFF), static_cast<uint8_t>((dib_size >> 24) & 0xFF),
        static_cast<uint8_t>(width & 0xFF), static_cast<uint8_t>((width >> 8) & 0xFF),
        static_cast<uint8_t>((width >> 16) & 0xFF), static_cast<uint8_t>((width >> 24) & 0xFF),
        static_cast<uint8_t>(height & 0xFF), static_cast<uint8_t>((height >> 8) & 0xFF),
        static_cast<uint8_t>((height >> 16) & 0xFF), static_cast<uint8_t>((height >> 24) & 0xFF),
        static_cast<uint8_t>(planes & 0xFF), static_cast<uint8_t>((planes >> 8) & 0xFF),
        static_cast<uint8_t>(bpp & 0xFF), static_cast<uint8_t>((bpp >> 8) & 0xFF),
        0, 0, 0, 0, // No compression (BI_RGB)
        static_cast<uint8_t>(img_size & 0xFF), static_cast<uint8_t>((img_size >> 8) & 0xFF),
        static_cast<uint8_t>((img_size >> 16) & 0xFF), static_cast<uint8_t>((img_size >> 24) & 0xFF),
        0x13, 0x0B, 0, 0, // 2835 ppm print resolution
        0x13, 0x0B, 0, 0,
        0, 0, 0, 0,
        0, 0, 0, 0
    };

    out.write(reinterpret_cast<const char*>(file_header), sizeof(file_header));
    out.write(reinterpret_cast<const char*>(dib_header), sizeof(dib_header));
    out.write(reinterpret_cast<const char*>(pixels.data()), pixels.size());
    out.close();

    return true;
}

WelcomeGeometry ShaderRenderer::get_welcome_geometry(int win_w, int win_h, bool is_fullscreen) {
    WelcomeGeometry geom;
    if (win_w <= 0 || win_h <= 0) return geom;

    geom.scale = std::clamp(std::min(static_cast<float>(win_w) / 1280.0f, static_cast<float>(win_h) / 720.0f), 0.78f, 1.75f);
    geom.header_y = is_fullscreen ? 0.0f : kMenuBarHeight;
    geom.header_h = 0.0f; // Redundant VMP header strip removed for clean viewport

    geom.center_x = win_w * 0.5f;
    float usable_h = static_cast<float>(win_h) - geom.header_y;
    geom.center_y = geom.header_y + usable_h * 0.365f;

    geom.outer_ring_r = 68.0f * geom.scale;
    geom.inner_ring_r = 53.0f * geom.scale;

    // Floating 3-action capsule dock (Open File | Select Folder | Show Videos)
    float pad = 7.0f * geom.scale;
    geom.btn_h = 40.0f * geom.scale;
    geom.dock_h = geom.btn_h + pad * 2.0f;

    geom.btn_open_w = 136.0f * geom.scale;
    geom.btn_folder_w = 152.0f * geom.scale;
    geom.btn_videos_w = 148.0f * geom.scale;
    float seg_gap = 16.0f * geom.scale;

    geom.dock_w = pad * 2.0f + geom.btn_open_w + seg_gap + geom.btn_folder_w + seg_gap + geom.btn_videos_w;
    geom.dock_x = geom.center_x - geom.dock_w * 0.5f;
    geom.dock_y = geom.center_y + geom.outer_ring_r + 124.0f * geom.scale;

    geom.btn_y = geom.dock_y + pad;
    geom.btn_open_x = geom.dock_x + pad;
    geom.btn_folder_x = geom.btn_open_x + geom.btn_open_w + seg_gap;
    geom.btn_videos_x = geom.btn_folder_x + geom.btn_folder_w + seg_gap;

    return geom;
}

int ShaderRenderer::hit_test_welcome_screen(int win_w, int win_h, double mx, double my, bool is_fullscreen) {
    auto geom = get_welcome_geometry(win_w, win_h, is_fullscreen);
    // 1: Open File (dock button only; center play icon is decorative)
    if (mx >= geom.btn_open_x && mx <= geom.btn_open_x + geom.btn_open_w &&
        my >= geom.btn_y && my <= geom.btn_y + geom.btn_h) {
        return 1;
    }
    // 2: Select Folder
    if (mx >= geom.btn_folder_x && mx <= geom.btn_folder_x + geom.btn_folder_w &&
        my >= geom.btn_y && my <= geom.btn_y + geom.btn_h) {
        return 2;
    }
    // 3: Show Videos
    if (mx >= geom.btn_videos_x && mx <= geom.btn_videos_x + geom.btn_videos_w &&
        my >= geom.btn_y && my <= geom.btn_y + geom.btn_h) {
        return 3;
    }
    return 0;
}

void ShaderRenderer::render_welcome_screen(int win_w, int win_h, double mouse_x, double mouse_y, bool is_fullscreen, const std::string& hw_label, float dock_pill_pos, float dock_hover_boost) {
    (void)hw_label;
    (void)mouse_x;
    (void)mouse_y;
    if (win_w <= 0 || win_h <= 0) return;
    glViewport(0, 0, win_w, win_h);
    // Deep midnight obsidian canvas (#060A11)
    glClearColor(0.024f, 0.039f, 0.067f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    auto geom = get_welcome_geometry(win_w, win_h, is_fullscreen);
    float s = geom.scale;

    // 1. Cinematic ambient radial spotlight behind center hero
    float big_glow_r = std::min(static_cast<float>(win_w), static_cast<float>(win_h)) * 0.68f;
    draw_ui_radial_glow(geom.center_x, geom.center_y + 24.0f * s, big_glow_r, 2.2f,
                        0.055f, 0.165f, 0.255f, 0.58f, 1.0f, win_w, win_h);
    draw_ui_radial_glow(geom.center_x, geom.center_y, 145.0f * s, 2.6f,
                        0.04f, 0.55f, 0.85f, 0.17f, 1.0f, win_w, win_h);

    // 2. Center decorative play glyph (non-interactive; concentric rings removed)
    float play_icon_sz = 44.0f * s;
    float icon_x = std::round(geom.center_x + (2.0f * s) - (72.0f / 128.0f) * play_icon_sz);
    float icon_y = std::round(geom.center_y - play_icon_sz * 0.5f);
    draw_ui_icon(tex_icon_play, icon_x, icon_y, play_icon_sz, play_icon_sz,
                 0.09f, 0.78f, 1.0f, 0.92f, 1.0f, win_w, win_h);

    // 3. Hero Title ("VMP" with refined letter spacing) & Subtitle
    float title_sz = 38.0f * s;
    float tracking = 6.0f * s;
    std::string letters[3] = { "V", "M", "P" };
    float total_title_w = 0.0f;
    float letter_ws[3] = { 0.0f, 0.0f, 0.0f };
    for (int i = 0; i < 3; ++i) {
        letter_ws[i] = get_text_width(letters[i], title_sz);
        total_title_w += letter_ws[i];
    }
    total_title_w += tracking * 2.0f;
    float tx = geom.center_x - total_title_w * 0.5f;
    float ty = geom.center_y + geom.outer_ring_r + 30.0f * s;
    for (int i = 0; i < 3; ++i) {
        draw_ui_text(letters[i], tx, ty, title_sz, 0.97f, 0.98f, 0.99f, 1.0f, 1.0f, win_w, win_h);
        tx += letter_ws[i] + tracking;
    }

    std::string subtitle = "Drag & drop a video file anywhere to start";
    float sub_sz = 14.5f * s;
    float sub_w = get_text_width(subtitle, sub_sz);
    draw_ui_text(subtitle, geom.center_x - sub_w * 0.5f, ty + title_sz + 18.0f * s,
                 sub_sz, 0.55f, 0.62f, 0.72f, 0.92f, 1.0f, win_w, win_h);

    // 4. Floating 3-Action Capsule Dock (no dividers, animated sliding halo)
    auto lerp_f = [](float a, float b, float t) -> float { return a + (b - a) * t; };
    float pill_pos = std::clamp(dock_pill_pos, 0.0f, 2.0f);
    float hover_boost = std::clamp(dock_hover_boost, 0.0f, 1.0f);

    float bx[3] = { geom.btn_open_x, geom.btn_folder_x, geom.btn_videos_x };
    float bw[3] = { geom.btn_open_w, geom.btn_folder_w, geom.btn_videos_w };
    int seg = (pill_pos < 1.0f) ? 0 : 1;
    float frac = pill_pos - static_cast<float>(seg);
    float pill_x = lerp_f(bx[seg], bx[seg + 1], frac);
    float pill_w = lerp_f(bw[seg], bw[seg + 1], frac);
    float pill_y = geom.btn_y;
    float pill_h = geom.btn_h;

    float dock_bg_r = 0.055f, dock_bg_g = 0.086f, dock_bg_b = 0.141f;
    float pill_bg_r = lerp_f(0.065f, 0.090f, hover_boost);
    float pill_bg_g = lerp_f(0.165f, 0.240f, hover_boost);
    float pill_bg_b = lerp_f(0.265f, 0.370f, hover_boost);

    // Subtle ambient cyan glow beneath the capsule following the sliding halo
    draw_ui_radial_glow(pill_x + pill_w * 0.5f, pill_y + pill_h * 0.5f, pill_w * 0.85f, 2.5f,
                        0.05f, 0.62f, 0.96f, 0.11f + 0.08f * hover_boost, 1.0f, win_w, win_h);

    float dock_r = geom.dock_h * 0.5f;
    draw_ui_rounded_rect(geom.dock_x - 1.0f, geom.dock_y - 1.0f, geom.dock_w + 2.0f, geom.dock_h + 2.0f,
                         dock_r + 1.0f, 0.14f, 0.22f, 0.32f, 0.85f, 1.0f, win_w, win_h);
    draw_ui_rounded_rect(geom.dock_x, geom.dock_y, geom.dock_w, geom.dock_h,
                         dock_r, dock_bg_r, dock_bg_g, dock_bg_b, 0.94f, 1.0f, win_w, win_h);

    float btn_r = geom.btn_h * 0.5f;
    float btn_font = 13.5f * s;

    // Animated sliding cyan halo & pill highlight
    draw_ui_rounded_rect(pill_x - 3.5f * s, pill_y - 3.5f * s, pill_w + 7.0f * s, pill_h + 7.0f * s,
                         btn_r + 3.5f * s, 0.05f, 0.68f, 0.98f, 0.08f + 0.07f * hover_boost, 1.0f, win_w, win_h);
    draw_ui_rounded_rect(pill_x - 2.0f * s, pill_y - 2.0f * s, pill_w + 4.0f * s, pill_h + 4.0f * s,
                         btn_r + 2.0f * s, 0.05f, 0.72f, 1.00f, 0.14f + 0.10f * hover_boost, 1.0f, win_w, win_h);
    draw_ui_rounded_rect(pill_x - 1.0f, pill_y - 1.0f, pill_w + 2.0f, pill_h + 2.0f,
                         btn_r + 1.0f, 0.05f, lerp_f(0.45f, 0.76f, hover_boost), lerp_f(0.70f, 1.00f, hover_boost),
                         lerp_f(0.58f, 0.92f, hover_boost), 1.0f, win_w, win_h);
    draw_ui_rounded_rect(pill_x, pill_y, pill_w, pill_h,
                         btn_r, pill_bg_r, pill_bg_g, pill_bg_b, 0.98f, 1.0f, win_w, win_h);

    auto cutout_color = [&](float ix, float iw, float& out_r, float& out_g, float& out_b) {
        float ov = (std::min(ix + iw, pill_x + pill_w) - std::max(ix, pill_x)) / std::max(iw, 1.0f);
        float t = std::clamp(ov, 0.0f, 1.0f);
        out_r = lerp_f(dock_bg_r, pill_bg_r, t);
        out_g = lerp_f(dock_bg_g, pill_bg_g, t);
        out_b = lerp_f(dock_bg_b, pill_bg_b, t);
    };
    auto active_weight = [&](int idx) -> float {
        float w = std::clamp(1.0f - std::abs(pill_pos - static_cast<float>(idx)), 0.0f, 1.0f);
        return w * w * (3.0f - 2.0f * w);
    };

    // Helper: tiny crisp minimalist line icons drawn with rounded rects
    auto draw_open_file_icon = [&](float ix, float iy, float isz, float cr, float cg, float cb, float ca) {
        float br, bg, bb;
        cutout_color(ix, isz * 0.82f, br, bg, bb);
        draw_ui_rounded_rect(ix, iy, isz * 0.82f, isz, 2.0f * s, cr, cg, cb, ca, 1.0f, win_w, win_h);
        draw_ui_rounded_rect(ix + 1.5f * s, iy + 1.5f * s, isz * 0.82f - 3.0f * s, isz - 3.0f * s, 1.0f * s,
                             br, bg, bb, 1.0f, 1.0f, win_w, win_h);
        draw_ui_icon(tex_icon_play, ix + isz * 0.16f, iy + isz * 0.24f, isz * 0.52f, isz * 0.52f, cr, cg, cb, ca, 1.0f, win_w, win_h);
    };
    auto draw_folder_icon = [&](float ix, float iy, float isz, float cr, float cg, float cb, float ca) {
        float br, bg, bb;
        cutout_color(ix, isz, br, bg, bb);
        draw_ui_rounded_rect(ix, iy + isz * 0.10f, isz * 0.44f, isz * 0.28f, 1.5f * s, cr, cg, cb, ca, 1.0f, win_w, win_h);
        draw_ui_rounded_rect(ix, iy + isz * 0.24f, isz, isz * 0.68f, 2.0f * s, cr, cg, cb, ca, 1.0f, win_w, win_h);
        draw_ui_rounded_rect(ix + 1.5f * s, iy + isz * 0.24f + 1.5f * s, isz - 3.0f * s, isz * 0.68f - 3.0f * s, 1.0f * s,
                             br, bg, bb, 1.0f, 1.0f, win_w, win_h);
    };
    auto draw_videos_icon = [&](float ix, float iy, float isz, float cr, float cg, float cb, float ca) {
        float br, bg, bb;
        cutout_color(ix, isz, br, bg, bb);
        draw_ui_rounded_rect(ix, iy + isz * 0.12f, isz, isz * 0.76f, 2.0f * s, cr, cg, cb, ca, 1.0f, win_w, win_h);
        draw_ui_rounded_rect(ix + 1.5f * s, iy + isz * 0.12f + 1.5f * s, isz - 3.0f * s, isz * 0.76f - 3.0f * s, 1.0f * s,
                             br, bg, bb, 1.0f, 1.0f, win_w, win_h);
        draw_ui_rect(ix + isz * 0.28f, iy + isz * 0.14f, 1.2f * s, isz * 0.72f, cr, cg, cb, ca * 0.7f, 1.0f, win_w, win_h);
        draw_ui_rect(ix + isz * 0.72f, iy + isz * 0.14f, 1.2f * s, isz * 0.72f, cr, cg, cb, ca * 0.7f, 1.0f, win_w, win_h);
        draw_ui_rect(ix + 1.5f * s, iy + isz * 0.50f, isz - 3.0f * s, 1.1f * s, cr, cg, cb, ca * 0.55f, 1.0f, win_w, win_h);
    };

    // Button 1: Open File
    {
        float w = active_weight(0);
        std::string lbl = "Open File";
        float isz = 15.0f * s;
        float igap = 8.0f * s;
        float tw = get_text_width(lbl, btn_font);
        float start_x = geom.btn_open_x + (geom.btn_open_w - (isz * 0.85f + igap + tw)) * 0.5f;
        draw_open_file_icon(start_x, geom.btn_y + (geom.btn_h - isz) * 0.5f, isz,
                            lerp_f(0.72f, 0.12f, w), lerp_f(0.78f, 0.78f, w), lerp_f(0.88f, 1.00f, w), lerp_f(0.95f, 1.00f, w));
        draw_ui_text(lbl, start_x + isz * 0.85f + igap, geom.btn_y + (geom.btn_h - btn_font) * 0.5f + 0.5f * s,
                     btn_font, lerp_f(0.82f, 0.16f, w), lerp_f(0.86f, 0.82f, w), lerp_f(0.92f, 1.00f, w),
                     lerp_f(0.96f, 1.00f, w), 1.0f, win_w, win_h);
    }

    // Button 2: Select Folder
    {
        float w = active_weight(1);
        std::string lbl = "Select Folder";
        float isz = 15.0f * s;
        float igap = 8.0f * s;
        float tw = get_text_width(lbl, btn_font);
        float start_x = geom.btn_folder_x + (geom.btn_folder_w - (isz + igap + tw)) * 0.5f;
        draw_folder_icon(start_x, geom.btn_y + (geom.btn_h - isz) * 0.5f, isz,
                         lerp_f(0.72f, 0.12f, w), lerp_f(0.78f, 0.78f, w), lerp_f(0.88f, 1.00f, w), lerp_f(0.95f, 1.00f, w));
        draw_ui_text(lbl, start_x + isz + igap, geom.btn_y + (geom.btn_h - btn_font) * 0.5f + 0.5f * s,
                     btn_font, lerp_f(0.82f, 0.16f, w), lerp_f(0.86f, 0.82f, w), lerp_f(0.92f, 1.00f, w),
                     lerp_f(0.96f, 1.00f, w), 1.0f, win_w, win_h);
    }

    // Button 3: Show Videos
    {
        float w = active_weight(2);
        std::string lbl = "Show Videos";
        float isz = 15.0f * s;
        float igap = 8.0f * s;
        float tw = get_text_width(lbl, btn_font);
        float start_x = geom.btn_videos_x + (geom.btn_videos_w - (isz + igap + tw)) * 0.5f;
        draw_videos_icon(start_x, geom.btn_y + (geom.btn_h - isz) * 0.5f, isz,
                         lerp_f(0.72f, 0.12f, w), lerp_f(0.78f, 0.78f, w), lerp_f(0.88f, 1.00f, w), lerp_f(0.95f, 1.00f, w));
        draw_ui_text(lbl, start_x + isz + igap, geom.btn_y + (geom.btn_h - btn_font) * 0.5f + 0.5f * s,
                     btn_font, lerp_f(0.82f, 0.16f, w), lerp_f(0.86f, 0.82f, w), lerp_f(0.92f, 1.00f, w),
                     lerp_f(0.96f, 1.00f, w), 1.0f, win_w, win_h);
    }

    // 5. Whisper-quiet bottom status line (keyboard hints only)
    float status_sz = 12.0f * s;
    float status_y = static_cast<float>(win_h) - 24.0f * s;
    float pad_x = 20.0f * s;

    std::string right_hints = "Space Play  •  F Fullscreen  •  Shift+H HW/CPU";
    float right_w = get_text_width(right_hints, status_sz);
    draw_ui_text(right_hints, static_cast<float>(win_w) - pad_x - right_w, status_y, status_sz,
                 0.48f, 0.55f, 0.66f, 0.85f, 1.0f, win_w, win_h);
}

GLuint ShaderRenderer::create_rgb_texture(const uint8_t* rgb_data, int width, int height) {
    if (!rgb_data || width <= 0 || height <= 0) return 0;
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, width, height, 0, GL_RGB, GL_UNSIGNED_BYTE, rgb_data);
    return tex;
}

GalleryGeometry ShaderRenderer::get_gallery_geometry(int win_w, int win_h, size_t item_count, float scroll_y, bool is_fullscreen) {
    GalleryGeometry g;
    if (win_w <= 0 || win_h <= 0) return g;

    float menu_bar_h = is_fullscreen ? 0.0f : kMenuBarHeight;
    g.header_y = menu_bar_h;
    g.header_h = 56.0f;
    g.grid_top = g.header_y + g.header_h + 18.0f;

    g.pad_x = 24.0f;
    g.gap_x = 18.0f;
    g.gap_y = 20.0f;
    g.sbar_w = 8.0f;

    // Reserve 20px on the right for the sleek scrollbar
    float sbar_reserve = 20.0f;
    float avail_w = static_cast<float>(win_w) - 2.0f * g.pad_x - sbar_reserve;
    if (avail_w < 100.0f) avail_w = 100.0f;

    // 5 cards per row on desktop (width >= 1000px):
    if (avail_w >= 1000.0f) {
        g.num_cols = 5;
    } else {
        g.num_cols = std::max(2, std::min(4, static_cast<int>((avail_w + g.gap_x) / 240.0f)));
    }

    g.card_w = (avail_w - static_cast<float>(g.num_cols - 1) * g.gap_x) / static_cast<float>(g.num_cols);
    g.inner_pad = 7.0f;
    g.thumb_w = g.card_w - 2.0f * g.inner_pad;
    g.thumb_h = g.thumb_w * (9.0f / 16.0f);
    g.text_h = 64.0f;
    g.card_h = g.inner_pad + g.thumb_h + g.text_h;

    g.num_rows = (static_cast<int>(item_count) + g.num_cols - 1) / g.num_cols;
    g.total_content_h = (g.num_rows > 0) ? (static_cast<float>(g.num_rows) * (g.card_h + g.gap_y) - g.gap_y) : 0.0f;
    g.view_height = static_cast<float>(win_h) - g.grid_top - 10.0f;
    if (g.view_height < 50.0f) g.view_height = 50.0f;

    g.max_scroll_y = std::max(0.0f, g.total_content_h - g.view_height + 20.0f);

    // Right-Hand Scrollbar Geometry
    g.sbar_x = static_cast<float>(win_w) - g.sbar_w - 6.0f;
    g.sbar_track_y = g.grid_top;
    g.sbar_track_h = static_cast<float>(win_h) - g.grid_top - 12.0f;
    if (g.sbar_track_h < 40.0f) g.sbar_track_h = 40.0f;

    if (g.total_content_h > 0.0f) {
        float ratio = g.view_height / g.total_content_h;
        g.thumb_h_bar = std::clamp(ratio * g.sbar_track_h, 36.0f, g.sbar_track_h);
    } else {
        g.thumb_h_bar = g.sbar_track_h;
    }

    float scroll_pct = (g.max_scroll_y > 0.0f) ? std::clamp(scroll_y / g.max_scroll_y, 0.0f, 1.0f) : 0.0f;
    g.thumb_y_bar = g.sbar_track_y + scroll_pct * (g.sbar_track_h - g.thumb_h_bar);

    return g;
}

void ShaderRenderer::render_folder_gallery(int win_w, int win_h, double mouse_x, double mouse_y,
                                           const std::string& folder_path, const std::vector<FolderMediaItem>& items,
                                           float scroll_y, bool is_fullscreen, bool is_dragging_scrollbar) {
    if (win_w <= 0 || win_h <= 0) return;
    glViewport(0, 0, win_w, win_h);
    glClearColor(0.035f, 0.045f, 0.075f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    auto geom = get_gallery_geometry(win_w, win_h, items.size(), scroll_y, is_fullscreen);

    if (items.empty()) {
        std::string empty_msg = "NO MEDIA FILES FOUND IN THIS FOLDER";
        float msg_w = get_text_width(empty_msg, 16.0f);
        draw_ui_text(empty_msg, (win_w - msg_w) / 2.0f, win_h / 2.0f - 20.0f, 16.0f, 0.8f, 0.8f, 0.8f, 0.7f, 1.0f, win_w, win_h);
    } else {
        // Scissor test to cleanly mask cards under header
        glEnable(GL_SCISSOR_TEST);
        int scissor_bottom = 0;
        int scissor_h = std::max(0, win_h - static_cast<int>(geom.header_y + geom.header_h));
        glScissor(0, scissor_bottom, win_w, scissor_h);

        float thumb_radius = 8.0f;

        for (size_t i = 0; i < items.size(); i++) {
            int r = static_cast<int>(i) / geom.num_cols;
            int c = static_cast<int>(i) % geom.num_cols;

            float card_x = geom.pad_x + static_cast<float>(c) * (geom.card_w + geom.gap_x);
            float card_y = geom.grid_top + static_cast<float>(r) * (geom.card_h + geom.gap_y) - scroll_y;

            if (card_y + geom.card_h < geom.grid_top || card_y > static_cast<float>(win_h) + 20.0f) {
                continue;
            }

            bool card_hover = (!is_dragging_scrollbar &&
                               mouse_x >= card_x && mouse_x <= card_x + geom.card_w &&
                               mouse_y >= std::max(geom.grid_top, card_y) && mouse_y <= std::min(static_cast<float>(win_h), card_y + geom.card_h));

            // Card Outer Border and Background Surface (consistent subtle border without any glowing lines)
            draw_ui_rounded_rect(card_x - 1.0f, card_y - 1.0f, geom.card_w + 2.0f, geom.card_h + 2.0f, 13.0f, 0.14f, 0.18f, 0.26f, 0.80f, 1.0f, win_w, win_h);
            draw_ui_rounded_rect(card_x, card_y, geom.card_w, geom.card_h, 12.0f, 0.06f, 0.08f, 0.12f, 0.96f, 1.0f, win_w, win_h);

            // Inner Thumbnail Placement
            float thumb_x = card_x + geom.inner_pad;
            float thumb_y = card_y + geom.inner_pad;

            // Dark base underneath thumbnail
            draw_ui_rounded_rect(thumb_x, thumb_y, geom.thumb_w, geom.thumb_h, thumb_radius, 0.03f, 0.04f, 0.07f, 1.0f, 1.0f, win_w, win_h);

            if (items[i].thumb_tex != 0) {
                draw_ui_rounded_icon(items[i].thumb_tex, thumb_x, thumb_y, geom.thumb_w, geom.thumb_h, thumb_radius, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, win_w, win_h);
            } else {
                float ph_icon_sz = 34.0f;
                float ph_x = std::round(thumb_x + geom.thumb_w / 2.0f - (72.0f / 128.0f) * ph_icon_sz);
                float ph_y = std::round(thumb_y + (geom.thumb_h - ph_icon_sz) / 2.0f);
                draw_ui_icon(tex_icon_play, ph_x, ph_y, ph_icon_sz, ph_icon_sz, 0.0f, 0.75f, 1.0f, 0.40f, 1.0f, win_w, win_h);
            }

            // Thumbnail Top-Left Index Tag
            char idx_buf[16];
            snprintf(idx_buf, sizeof(idx_buf), "#%02d", static_cast<int>(i) + 1);
            float tag_txt_w = get_text_width(idx_buf, 11.0f);
            float tag_w = tag_txt_w + 12.0f;
            float tag_h = 19.0f;
            float tag_x = thumb_x + 8.0f;
            float tag_y = thumb_y + 8.0f;
            draw_ui_rounded_rect(tag_x, tag_y, tag_w, tag_h, 5.0f, 0.02f, 0.03f, 0.06f, 0.75f, 1.0f, win_w, win_h);
            draw_ui_text(idx_buf, tag_x + 6.0f, tag_y + 4.0f, 11.0f, 0.0f, 0.85f, 1.0f, 0.90f, 1.0f, win_w, win_h);

            // Thumbnail Bottom-Right DURATION BADGE
            std::string dur_str = items[i].duration_str.empty() ? "00:00" : items[i].duration_str;
            float dur_txt_w = get_text_width(dur_str, 11.5f);
            float dur_w = dur_txt_w + 14.0f;
            float dur_h = 20.0f;
            float dur_x = thumb_x + geom.thumb_w - dur_w - 8.0f;
            float dur_y = thumb_y + geom.thumb_h - dur_h - 8.0f;
            draw_ui_rounded_rect(dur_x, dur_y, dur_w, dur_h, 5.0f, 0.02f, 0.03f, 0.06f, 0.85f, 1.0f, win_w, win_h);
            draw_ui_text(dur_str, dur_x + 7.0f, dur_y + 4.5f, 11.5f, 1.0f, 1.0f, 1.0f, 0.98f, 1.0f, win_w, win_h);

            // Hover Play Overlay in Center of Thumbnail
            if (card_hover) {
                draw_ui_rounded_rect(thumb_x, thumb_y, geom.thumb_w, geom.thumb_h, thumb_radius, 0.0f, 0.0f, 0.0f, 0.35f, 1.0f, win_w, win_h);
                // Center circle in the exact geometric center of thumbnail
                float center_x = thumb_x + geom.thumb_w / 2.0f;
                float center_y = thumb_y + geom.thumb_h / 2.0f;
                float play_btn_r = 22.0f;
                draw_ui_circle(center_x, center_y, play_btn_r, 0.0f, 0.82f, 1.0f, 0.95f, 1.0f, win_w, win_h);

                // Dead-center play triangle icon inside the circle (optically balanced: 15px margins on both left and right)
                float play_icon_sz = 28.0f;
                float icon_x = std::round(center_x + 1.2f - (72.0f / 128.0f) * play_icon_sz);
                float icon_y = std::round(center_y - play_icon_sz * 0.5f);
                draw_ui_icon(tex_icon_play, icon_x, icon_y, play_icon_sz, play_icon_sz, 0.02f, 0.05f, 0.10f, 1.0f, 1.0f, win_w, win_h);
            }

            // Title in bottom part of card
            float avail_title_w = geom.card_w - 24.0f;
            std::string fname = items[i].filename;
            if (get_text_width(fname, 14.0f) > avail_title_w && fname.length() > 6) {
                while (fname.length() > 4 && get_text_width(fname + "...", 14.0f) > avail_title_w) {
                    fname.pop_back();
                }
                fname += "...";
            }
            float title_y = thumb_y + geom.thumb_h + 10.0f;
            if (card_hover) {
                draw_ui_text(fname, card_x + 12.0f, title_y, 14.0f, 0.0f, 0.88f, 1.0f, 1.0f, 1.0f, win_w, win_h);
            } else {
                draw_ui_text(fname, card_x + 12.0f, title_y, 14.0f, 0.95f, 0.96f, 0.98f, 0.95f, 1.0f, win_w, win_h);
            }

            // Unified Metadata Row: Folder • Size
            float meta_y = title_y + 23.0f;
            float cur_meta_x = card_x + 12.0f;

            if (!items[i].folder_name.empty()) {
                std::string fld = items[i].folder_name;
                float size_w = get_text_width(items[i].size_str, 11.5f);
                float max_fld_w = avail_title_w - size_w - 24.0f;
                if (max_fld_w < 40.0f) max_fld_w = 40.0f;
                if (get_text_width(fld, 11.5f) > max_fld_w && fld.length() > 4) {
                    while (fld.length() > 3 && get_text_width(fld + "...", 11.5f) > max_fld_w) {
                        fld.pop_back();
                    }
                    fld += "...";
                }
                draw_ui_text(fld, cur_meta_x, meta_y, 11.5f, 0.0f, 0.75f, 0.92f, 0.85f, 1.0f, win_w, win_h);
                cur_meta_x += get_text_width(fld, 11.5f) + 8.0f;

                // Separator Dot
                draw_ui_circle(cur_meta_x + 2.0f, meta_y + 6.0f, 2.0f, 0.40f, 0.48f, 0.58f, 0.70f, 1.0f, win_w, win_h);
                cur_meta_x += 12.0f;
            }

            draw_ui_text(items[i].size_str, cur_meta_x, meta_y, 11.5f, 0.60f, 0.68f, 0.78f, 0.85f, 1.0f, win_w, win_h);
        }

        glDisable(GL_SCISSOR_TEST);

        // Right-Side Smooth Scrollbar
        if (geom.max_scroll_y > 0.0f) {
            bool sbar_hover = (mouse_x >= geom.sbar_x - 6.0f && mouse_x <= static_cast<double>(win_w) &&
                               mouse_y >= geom.sbar_track_y && mouse_y <= geom.sbar_track_y + geom.sbar_track_h);
            bool thumb_hover = (mouse_x >= geom.sbar_x - 6.0f && mouse_x <= static_cast<double>(win_w) &&
                                mouse_y >= geom.thumb_y_bar && mouse_y <= geom.thumb_y_bar + geom.thumb_h_bar);

            // Scrollbar Track
            draw_ui_rounded_rect(geom.sbar_x, geom.sbar_track_y, geom.sbar_w, geom.sbar_track_h,
                                 geom.sbar_w * 0.5f, 0.08f, 0.11f, 0.16f, 0.35f, 1.0f, win_w, win_h);

            // Scrollbar Thumb (constant sleek appearance, does not light up on hover)
            float bar_radius = geom.sbar_w * 0.5f;
            draw_ui_rounded_rect(geom.sbar_x, geom.thumb_y_bar, geom.sbar_w, geom.thumb_h_bar,
                                 bar_radius, 0.26f, 0.32f, 0.42f, 0.65f, 1.0f, win_w, win_h);
        }
    }

    // Top Header Bar
    draw_ui_rect(0, geom.header_y, win_w, geom.header_h, 0.05f, 0.07f, 0.12f, 0.98f, 1.0f, win_w, win_h);
    draw_ui_rect(0, geom.header_y + geom.header_h - 1.0f, win_w, 1.0f, 0.14f, 0.18f, 0.26f, 0.70f, 1.0f, win_w, win_h);

    // Folder Name Title
    std::string folder_display = "";
    if (folder_path == "ALL_VIDEOS" || folder_path.empty()) {
        folder_display = "VMP";
    } else {
        folder_display = "FOLDER: " + folder_path;
        if (folder_display.length() > 38) {
            folder_display = "FOLDER: ..." + folder_path.substr(folder_path.length() - 32);
        }
    }
    float title_font_sz = (folder_display == "VMP") ? 16.0f : 15.0f;
    draw_ui_text(folder_display, 24.0f, geom.header_y + 18.0f, title_font_sz, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, win_w, win_h);
    float title_w = get_text_width(folder_display, title_font_sz);
    std::string count_str = std::to_string(items.size()) + " Videos";
    float cnt_txt_w = get_text_width(count_str, 11.5f);
    float badge_w = cnt_txt_w + 16.0f;
    float badge_x = 24.0f + title_w + 12.0f;
    draw_ui_rounded_rect(badge_x, geom.header_y + 17.0f, badge_w, 22.0f, 11.0f, 0.10f, 0.15f, 0.24f, 0.90f, 1.0f, win_w, win_h);
    draw_ui_text(count_str, badge_x + 8.0f, geom.header_y + 22.0f, 11.5f, 0.0f, 0.85f, 1.0f, 0.95f, 1.0f, win_w, win_h);

    // "SELECT FOLDER" Button on Top Right (keeps clean dark color without lighting up)
    float chg_btn_w = 170.0f;
    float chg_btn_h = 32.0f;
    float chg_btn_x = win_w - chg_btn_w - 24.0f;
    float chg_btn_y = geom.header_y + 12.0f;

    std::string sel_txt = "SELECT FOLDER";
    float sel_w = get_text_width(sel_txt, 13.5f);
    float sel_x = chg_btn_x + (chg_btn_w - sel_w) / 2.0f;

    draw_ui_rounded_rect(chg_btn_x - 1.0f, chg_btn_y - 1.0f, chg_btn_w + 2.0f, chg_btn_h + 2.0f, 17.0f, 0.18f, 0.24f, 0.35f, 0.60f, 1.0f, win_w, win_h);
    draw_ui_rounded_rect(chg_btn_x, chg_btn_y, chg_btn_w, chg_btn_h, 16.0f, 0.10f, 0.14f, 0.22f, 0.90f, 1.0f, win_w, win_h);
    draw_ui_text(sel_txt, sel_x, chg_btn_y + 10.0f, 13.5f, 0.88f, 0.92f, 0.98f, 0.95f, 1.0f, win_w, win_h);
}

void ShaderRenderer::init_vlc_menus() {
    if (!vlc_menus.empty()) return;

    VlcMenuCategory media;
    media.title = "Media";
    media.items = {
        {"Open File...", "Ctrl+O", VlcMenuAction::MEDIA_OPEN_FILE},
        {"Open Network Stream...", "Ctrl+N", VlcMenuAction::MEDIA_OPEN_URL},
        {"Open Folder...", "O", VlcMenuAction::MEDIA_OPEN_FOLDER},
        {"Quit Application", "Esc", VlcMenuAction::MEDIA_QUIT}
    };

    VlcMenuCategory playback;
    playback.title = "Playback";
    playback.items = {
        {"Play / Pause", "Space", VlcMenuAction::PLAYBACK_TOGGLE_PAUSE},
        {"Forward 5s", "Right", VlcMenuAction::PLAYBACK_FORWARD},
        {"Rewind 5s", "Left", VlcMenuAction::PLAYBACK_REWIND}
    };

    VlcMenuCategory audio;
    audio.title = "Audio";
    audio.items = {
        {"Volume Up", "Up", VlcMenuAction::AUDIO_VOL_UP},
        {"Volume Down", "Down", VlcMenuAction::AUDIO_VOL_DOWN},
        {"Mute Audio", "M", VlcMenuAction::AUDIO_MUTE}
    };

    VlcMenuCategory video;
    video.title = "Video";
    video.items = {
        {"Fullscreen", "F", VlcMenuAction::VIDEO_FULLSCREEN},
        {"Aspect Ratio", "A", VlcMenuAction::VIDEO_ASPECT_RATIO}
    };

    VlcMenuCategory subtitle;
    subtitle.title = "Subtitle";
    subtitle.items = {
        {"Toggle Subtitles", "S", VlcMenuAction::SUBTITLE_TOGGLE},
        {"Delay Subtitle (-0.1s)", "Z", VlcMenuAction::SUBTITLE_DELAY_MINUS},
        {"Advance Subtitle (+0.1s)", "X", VlcMenuAction::SUBTITLE_DELAY_PLUS}
    };

    VlcMenuCategory tools;
    tools.title = "Tools";
    tools.items = {
        {"Video Telemetry & Stats", "I", VlcMenuAction::TOOLS_STATS}
    };

    VlcMenuCategory view;
    view.title = "View";
    view.items = {
        {"Folder Gallery", "G", VlcMenuAction::VIEW_GALLERY}
    };

    VlcMenuCategory help;
    help.title = "Help";
    help.items = {
        {"Check for Updates...", "", VlcMenuAction::HELP_CHECK_UPDATES},
        {"About VMP (Video Max Player)", "", VlcMenuAction::HELP_ABOUT}
    };

    vlc_menus = { media, playback, audio, video, subtitle, tools, view, help };
}

namespace {
struct MenuBoxRect {
    float x;
    float y;
    float w;
    float h;
};

MenuBoxRect compute_dropdown_rect(int win_w, int win_h, float cat_x, size_t item_count, float custom_x, float custom_y) {
    float card_w = ShaderRenderer::kDropdownWidth;
    float card_h = static_cast<float>(item_count) * ShaderRenderer::kMenuItemHeight + 8.0f;
    float drop_x = (custom_x >= 0.0f) ? custom_x : std::max(4.0f, std::min(cat_x, static_cast<float>(win_w) - card_w - 10.0f));
    float drop_y = (custom_y >= 0.0f) ? custom_y : ShaderRenderer::kMenuBarHeight;
    if (drop_y + card_h > static_cast<float>(win_h) - 10.0f) {
        drop_y = std::max(0.0f, static_cast<float>(win_h) - card_h - 10.0f);
    }
    return {drop_x, drop_y, card_w, card_h};
}

MenuBoxRect compute_context_root_rect(int win_w, int win_h, float ctx_x, float ctx_y, size_t cat_count) {
    float card_w = ShaderRenderer::kContextCardWidth;
    float card_h = static_cast<float>(cat_count) * ShaderRenderer::kMenuItemHeight + 8.0f;
    float root_x = std::max(4.0f, std::min(ctx_x, static_cast<float>(win_w) - card_w - 10.0f));
    float root_y = std::max(4.0f, std::min(ctx_y, static_cast<float>(win_h) - card_h - 10.0f));
    return {root_x, root_y, card_w, card_h};
}
} // namespace

void ShaderRenderer::set_menu_dpi_scale(float scale) {
#ifdef _WIN32
    float s = std::clamp(scale, 1.0f, 2.0f);
    kMenuUiScale = s;
    kMenuBarHeight = std::round(38.0f * s);
    kMenuItemHeight = std::round(34.0f * s);
    kDropdownWidth = std::round(300.0f * s);
    kContextCardWidth = std::round(200.0f * s);
#else
    (void)scale;
    kMenuUiScale = 1.0f;
    kMenuBarHeight = 32.0f;
    kMenuItemHeight = 30.0f;
    kDropdownWidth = 280.0f;
    kContextCardWidth = 185.0f;
#endif
}

void ShaderRenderer::render_vlc_menu_bar(int win_w, int win_h, double mouse_x, double mouse_y,
                                         int active_menu_idx, float menu_alpha) {
    if (win_w <= 0 || win_h <= 0 || menu_alpha <= 0.01f) return;
    init_vlc_menus();

    float menu_h = kMenuBarHeight;
#ifdef _WIN32
    float s = kMenuUiScale;
    float font_sz = 16.5f * s;
    float text_y = std::round(11.0f * s);
    float cur_x = std::round(10.0f * s);
    float pad_x = std::round(14.0f * s);
    float item_gap = std::round(4.0f * s);
    float pill_pad_y = std::round(4.0f * s);
    float pill_radius = 5.0f * s;
#else
    float font_sz = 14.5f;
    float text_y = 9.0f;
    float cur_x = 8.0f;
    float pad_x = 12.0f;
    float item_gap = 2.0f;
    float pill_pad_y = 3.0f;
    float pill_radius = 4.0f;
#endif

    // Midnight Navy menu bar (#1A212D / RGB 26, 33, 45) matching Zero and Windows dark titlebar
    draw_ui_rect(0, 0, static_cast<float>(win_w), menu_h, 0.102f, 0.129f, 0.176f, 1.0f, menu_alpha, win_w, win_h);
    // Subtle Midnight border (#283548 / RGB 40, 53, 72) separating menu bar from viewport
    draw_ui_rect(0, menu_h - 1.0f, static_cast<float>(win_w), 1.0f, 0.157f, 0.208f, 0.282f, 0.85f, menu_alpha, win_w, win_h);

    for (size_t i = 0; i < vlc_menus.size(); ++i) {
        auto& cat = vlc_menus[i];
        float text_w = get_text_width(cat.title, font_sz);
        cat.x = cur_x;
        cat.width = std::round(text_w + pad_x * 2.0f);

        bool is_active = (static_cast<int>(i) == active_menu_idx);
        bool is_hovered = (mouse_x >= cat.x && mouse_x < cat.x + cat.width &&
                           mouse_y >= 0.0 && mouse_y < menu_h);

        if (is_active) {
            // Active menu pill (#0078D7 Windows Accent Blue)
            draw_ui_rounded_rect(cat.x, pill_pad_y, cat.width, menu_h - pill_pad_y * 2.0f, pill_radius,
                                 0.0f, 0.471f, 0.843f, 0.85f, menu_alpha, win_w, win_h);
            draw_ui_text(cat.title, cat.x + pad_x, text_y, font_sz,
                         1.0f, 1.0f, 1.0f, 1.0f, menu_alpha, win_w, win_h);
        } else if (is_hovered) {
            // Hover pill (#2C3A50)
            draw_ui_rounded_rect(cat.x, pill_pad_y, cat.width, menu_h - pill_pad_y * 2.0f, pill_radius,
                                 0.173f, 0.227f, 0.314f, 0.90f, menu_alpha, win_w, win_h);
            draw_ui_text(cat.title, cat.x + pad_x, text_y, font_sz,
                         1.0f, 1.0f, 1.0f, 1.0f, menu_alpha, win_w, win_h);
        } else {
            // Normal state: Clean Silver White (#E2E8F0)
            draw_ui_text(cat.title, cat.x + pad_x, text_y, font_sz,
                         0.886f, 0.910f, 0.941f, 0.98f, menu_alpha, win_w, win_h);
        }

        cur_x += cat.width + item_gap;
    }
}

void ShaderRenderer::render_vlc_dropdown(int win_w, int win_h, double mouse_x, double mouse_y, 
                                         int menu_idx, float custom_x, float custom_y) {
    if (win_w <= 0 || win_h <= 0 || menu_idx < 0 || menu_idx >= static_cast<int>(vlc_menus.size())) return;

    const auto& cat = vlc_menus[menu_idx];
    if (cat.items.empty()) return;

    MenuBoxRect box = compute_dropdown_rect(win_w, win_h, cat.x, cat.items.size(), custom_x, custom_y);
    float item_h = kMenuItemHeight;

    // Dropdown Outer Border (#283548)
    draw_ui_rounded_rect(box.x - 1.0f, box.y - 1.0f, box.w + 2.0f, box.h + 2.0f, 6.0f,
                         0.157f, 0.208f, 0.282f, 0.95f, 1.0f, win_w, win_h);

    // Dropdown Background Panel (#1A212D)
    draw_ui_rounded_rect(box.x, box.y, box.w, box.h, 5.0f,
                         0.102f, 0.129f, 0.176f, 0.98f, 1.0f, win_w, win_h);

    for (size_t i = 0; i < cat.items.size(); ++i) {
        const auto& item = cat.items[i];
        float it_y = box.y + 4.0f + static_cast<float>(i) * item_h;
#ifdef _WIN32
        float s = kMenuUiScale;
        float item_text_y = it_y + std::round(9.0f * s);
        float item_font_sz = 15.5f * s;
        float shortcut_font_sz = 13.5f * s;
        float item_pad_x = std::round(14.0f * s);
#else
        float item_text_y = it_y + 8.0f;
        float item_font_sz = 14.0f;
        float shortcut_font_sz = 12.5f;
        float item_pad_x = 14.0f;
#endif

        bool it_hover = (mouse_x >= box.x + 2.0f && mouse_x <= box.x + box.w - 2.0f &&
                         mouse_y >= it_y && mouse_y < it_y + item_h);

        if (it_hover) {
            draw_ui_rounded_rect(box.x + 3.0f, it_y + 1.0f, box.w - 6.0f, item_h - 2.0f, 4.0f,
                                 0.0f, 0.471f, 0.843f, 0.88f, 1.0f, win_w, win_h);
            draw_ui_text(item.label, box.x + item_pad_x, item_text_y, item_font_sz,
                         1.0f, 1.0f, 1.0f, 1.0f, 1.0f, win_w, win_h);
        } else {
            draw_ui_text(item.label, box.x + item_pad_x, item_text_y, item_font_sz,
                         0.886f, 0.910f, 0.941f, 0.98f, 1.0f, win_w, win_h);
        }

        if (!item.shortcut.empty()) {
            float sc_w = get_text_width(item.shortcut, shortcut_font_sz);
            float sc_x = box.x + box.w - sc_w - item_pad_x;
            draw_ui_text(item.shortcut, sc_x, item_text_y + 1.0f, shortcut_font_sz,
                         it_hover ? 0.92f : 0.553f, it_hover ? 0.95f : 0.608f, it_hover ? 1.0f : 0.690f, 0.95f, 1.0f, win_w, win_h);
        }
    }
}

int ShaderRenderer::hit_test_vlc_menu_bar(int win_w, int win_h, double mouse_x, double mouse_y) {
    if (win_w <= 0 || win_h <= 0) return -1;
    init_vlc_menus();
    if (mouse_y < 0.0 || mouse_y > kMenuBarHeight) return -1;

    for (size_t i = 0; i < vlc_menus.size(); ++i) {
        if (mouse_x >= vlc_menus[i].x && mouse_x < vlc_menus[i].x + vlc_menus[i].width) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

VlcMenuAction ShaderRenderer::hit_test_vlc_dropdown(int win_w, int win_h, double mouse_x, double mouse_y, 
                                                    int menu_idx, float custom_x, float custom_y) {
    if (win_w <= 0 || win_h <= 0 || menu_idx < 0 || menu_idx >= static_cast<int>(vlc_menus.size())) {
        return VlcMenuAction::NONE;
    }

    const auto& cat = vlc_menus[menu_idx];
    if (cat.items.empty()) return VlcMenuAction::NONE;

    MenuBoxRect box = compute_dropdown_rect(win_w, win_h, cat.x, cat.items.size(), custom_x, custom_y);
    if (mouse_x < box.x || mouse_x > box.x + box.w ||
        mouse_y < box.y || mouse_y > box.y + box.h) {
        return VlcMenuAction::NONE;
    }

    for (size_t i = 0; i < cat.items.size(); ++i) {
        float it_y = box.y + 4.0f + static_cast<float>(i) * kMenuItemHeight;
        if (mouse_y >= it_y && mouse_y < it_y + kMenuItemHeight) {
            return cat.items[i].action;
        }
    }

    return VlcMenuAction::NONE;
}

bool ShaderRenderer::is_mouse_inside_dropdown(int win_w, int win_h, double mouse_x, double mouse_y, 
                                              int menu_idx, float custom_x, float custom_y) {
    if (win_w <= 0 || win_h <= 0 || menu_idx < 0 || menu_idx >= static_cast<int>(vlc_menus.size())) return false;
    const auto& cat = vlc_menus[menu_idx];
    MenuBoxRect box = compute_dropdown_rect(win_w, win_h, cat.x, cat.items.size(), custom_x, custom_y);
    return (mouse_x >= box.x && mouse_x <= box.x + box.w &&
            mouse_y >= box.y && mouse_y <= box.y + box.h);
}

void ShaderRenderer::render_vlc_context_menu(int win_w, int win_h, double mouse_x, double mouse_y,
                                             float ctx_x, float ctx_y, int active_submenu_idx) {
    if (win_w <= 0 || win_h <= 0) return;
    init_vlc_menus();

    MenuBoxRect root = compute_context_root_rect(win_w, win_h, ctx_x, ctx_y, vlc_menus.size());
    float item_h = kMenuItemHeight;

    // Outer border (#283548)
    draw_ui_rounded_rect(root.x - 1.0f, root.y - 1.0f, root.w + 2.0f, root.h + 2.0f, 6.0f,
                         0.157f, 0.208f, 0.282f, 0.95f, 1.0f, win_w, win_h);
    // Background (#1A212D)
    draw_ui_rounded_rect(root.x, root.y, root.w, root.h, 5.0f,
                         0.102f, 0.129f, 0.176f, 0.98f, 1.0f, win_w, win_h);

    for (size_t i = 0; i < vlc_menus.size(); ++i) {
        float it_y = root.y + 4.0f + static_cast<float>(i) * item_h;
        bool it_hover = (mouse_x >= root.x + 2.0f && mouse_x <= root.x + root.w - 2.0f &&
                         mouse_y >= it_y && mouse_y < it_y + item_h);
        bool is_sub_active = (static_cast<int>(i) == active_submenu_idx);

#ifdef _WIN32
        float s = kMenuUiScale;
        float item_text_y = it_y + std::round(9.0f * s);
        float item_font_sz = 15.5f * s;
        float item_pad_x = std::round(14.0f * s);
        float arrow_x = root.x + root.w - std::round(20.0f * s);
#else
        float item_text_y = it_y + 8.0f;
        float item_font_sz = 14.0f;
        float item_pad_x = 14.0f;
        float arrow_x = root.x + root.w - 18.0f;
#endif
        if (it_hover || is_sub_active) {
            draw_ui_rounded_rect(root.x + 3.0f, it_y + 1.0f, root.w - 6.0f, item_h - 2.0f, 4.0f,
                                 0.0f, 0.471f, 0.843f, 0.88f, 1.0f, win_w, win_h);
            draw_ui_text(vlc_menus[i].title, root.x + item_pad_x, item_text_y, item_font_sz,
                         1.0f, 1.0f, 1.0f, 1.0f, 1.0f, win_w, win_h);
            draw_ui_text(">", arrow_x, item_text_y, item_font_sz,
                         1.0f, 1.0f, 1.0f, 1.0f, 1.0f, win_w, win_h);
        } else {
            draw_ui_text(vlc_menus[i].title, root.x + item_pad_x, item_text_y, item_font_sz,
                         0.886f, 0.910f, 0.941f, 0.98f, 1.0f, win_w, win_h);
            draw_ui_text(">", arrow_x, item_text_y, item_font_sz,
                         0.553f, 0.608f, 0.690f, 0.90f, 1.0f, win_w, win_h);
        }
    }

    // Render active submenu if open
    if (active_submenu_idx >= 0 && active_submenu_idx < static_cast<int>(vlc_menus.size())) {
        float sub_x = root.x + root.w + 2.0f;
        if (sub_x + kDropdownWidth > static_cast<float>(win_w)) {
            sub_x = root.x - (kDropdownWidth + 2.0f);
        }
        float sub_y = root.y + 4.0f + static_cast<float>(active_submenu_idx) * item_h;
        render_vlc_dropdown(win_w, win_h, mouse_x, mouse_y, active_submenu_idx, sub_x, sub_y);
    }
}

int ShaderRenderer::hit_test_vlc_context_menu_category(int win_w, int win_h, double mouse_x, double mouse_y,
                                                       float ctx_x, float ctx_y) {
    if (win_w <= 0 || win_h <= 0) return -1;
    init_vlc_menus();

    MenuBoxRect root = compute_context_root_rect(win_w, win_h, ctx_x, ctx_y, vlc_menus.size());
    if (mouse_x < root.x || mouse_x > root.x + root.w ||
        mouse_y < root.y || mouse_y > root.y + root.h) {
        return -1;
    }

    for (size_t i = 0; i < vlc_menus.size(); ++i) {
        float it_y = root.y + 4.0f + static_cast<float>(i) * kMenuItemHeight;
        if (mouse_y >= it_y && mouse_y < it_y + kMenuItemHeight) {
            return static_cast<int>(i);
        }
    }

    return -1;
}

bool ShaderRenderer::is_mouse_inside_context_menu(int win_w, int win_h, double mouse_x, double mouse_y,
                                                  float ctx_x, float ctx_y, int active_submenu_idx) {
    if (win_w <= 0 || win_h <= 0) return false;
    init_vlc_menus();

    MenuBoxRect root = compute_context_root_rect(win_w, win_h, ctx_x, ctx_y, vlc_menus.size());
    if (mouse_x >= root.x && mouse_x <= root.x + root.w &&
        mouse_y >= root.y && mouse_y <= root.y + root.h) {
        return true;
    }

    if (active_submenu_idx >= 0 && active_submenu_idx < static_cast<int>(vlc_menus.size())) {
        float sub_x = root.x + root.w + 2.0f;
        if (sub_x + kDropdownWidth > static_cast<float>(win_w)) {
            sub_x = root.x - (kDropdownWidth + 2.0f);
        }
        float sub_y = root.y + 4.0f + static_cast<float>(active_submenu_idx) * kMenuItemHeight;
        return is_mouse_inside_dropdown(win_w, win_h, mouse_x, mouse_y, active_submenu_idx, sub_x, sub_y);
    }

    return false;
}

void ShaderRenderer::render_about_dialog(int win_w, int win_h, double mouse_x, double mouse_y) {
    if (win_w <= 0 || win_h <= 0) return;

    // Translucent dark backdrop overlay
    draw_ui_rect(0.0f, 0.0f, static_cast<float>(win_w), static_cast<float>(win_h), 0.0f, 0.0f, 0.0f, 0.72f, 1.0f, win_w, win_h);

    float card_w = std::min(static_cast<float>(win_w) - 30.0f, 600.0f);
    float card_h = std::min(static_cast<float>(win_h) - 30.0f, 316.0f);
    float card_x = (static_cast<float>(win_w) - card_w) / 2.0f;
    float card_y = (static_cast<float>(win_h) - card_h) / 2.0f;

    // Main card body (no outer border)
    draw_ui_rounded_rect(card_x, card_y, card_w, card_h, 12.0f, 0.08f, 0.10f, 0.14f, 0.98f, 1.0f, win_w, win_h);

    // Header bar (38px height)
    draw_ui_rounded_rect(card_x, card_y, card_w, 38.0f, 12.0f, 0.13f, 0.16f, 0.22f, 0.98f, 1.0f, win_w, win_h);
    draw_ui_rect(card_x, card_y + 26.0f, card_w, 12.0f, 0.13f, 0.16f, 0.22f, 0.98f, 1.0f, win_w, win_h);
    draw_ui_rect(card_x, card_y + 38.0f, card_w, 1.0f, 0.20f, 0.25f, 0.35f, 0.85f, 1.0f, win_w, win_h);

    // Header Title (no indicator dot)
    draw_ui_text("About VMP", card_x + 24.0f, card_y + 13.0f, 14.0f, 0.95f, 0.96f, 0.98f, 1.0f, 1.0f, win_w, win_h);

    // Close button [X] at top-right
    float close_sz = 24.0f;
    float close_x = card_x + card_w - close_sz - 8.0f;
    float close_y = card_y + 7.0f;
    bool close_hover = (mouse_x >= close_x && mouse_x <= close_x + close_sz && mouse_y >= close_y && mouse_y <= close_y + close_sz);
    if (close_hover) {
        draw_ui_rounded_rect(close_x, close_y, close_sz, close_sz, 5.0f, 0.85f, 0.22f, 0.28f, 0.90f, 1.0f, win_w, win_h);
        float x_w = get_text_width("X", 11.0f);
        draw_ui_text("X", close_x + (close_sz - x_w) / 2.0f, close_y + 7.0f, 11.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, win_w, win_h);
    } else {
        draw_ui_rounded_rect(close_x, close_y, close_sz, close_sz, 5.0f, 0.20f, 0.24f, 0.32f, 0.60f, 1.0f, win_w, win_h);
        float x_w = get_text_width("X", 11.0f);
        draw_ui_text("X", close_x + (close_sz - x_w) / 2.0f, close_y + 7.0f, 11.0f, 0.70f, 0.75f, 0.85f, 0.90f, 1.0f, win_w, win_h);
    }

    // Logo & Header area
    float hero_y = card_y + 50.0f;
    float logo_sz = 44.0f;
    float logo_x = card_x + 24.0f;
    if (tex_icon_app) {
        draw_ui_icon(tex_icon_app, logo_x - 2.0f, hero_y - 2.0f, logo_sz + 4.0f, logo_sz + 4.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, win_w, win_h);
    }

    float hero_tx = logo_x + logo_sz + 16.0f;
    float title_sz = 20.0f;
    float title_y = hero_y + (logo_sz - title_sz) * 0.5f;
    draw_ui_text("VMP", hero_tx, title_y, title_sz, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, win_w, win_h);

    float vmp_w = get_text_width("VMP", title_sz);
    float ver_sz = 11.0f;
    float ver_w = get_text_width(VMP_VERSION_STRING, ver_sz);
    float badge_w = ver_w + 18.0f;
    float badge_h = 20.0f;
    float badge_x = hero_tx + vmp_w + 10.0f;
    float badge_y = hero_y + (logo_sz - badge_h) * 0.5f;
    draw_ui_rounded_rect(badge_x, badge_y, badge_w, badge_h, badge_h * 0.5f, 0.0f, 0.65f, 0.95f, 0.25f, 1.0f, win_w, win_h);
    draw_ui_text(VMP_VERSION_STRING, badge_x + (badge_w - ver_w) * 0.5f, badge_y + 5.0f, ver_sz, 0.0f, 0.88f, 1.0f, 1.0f, 1.0f, win_w, win_h);

    // Separator line
    draw_ui_rect(card_x + 24.0f, card_y + 110.0f, card_w - 48.0f, 1.0f, 0.16f, 0.20f, 0.28f, 0.80f, 1.0f, win_w, win_h);

    // Metadata rows
    float label_x = card_x + 24.0f;
    float val_x = card_x + 115.0f;
    float row_start_y = card_y + 122.0f;
    float row_gap = 25.0f;

    // Row 0: Developer
    draw_ui_text("Developer:", label_x, row_start_y, 12.5f, 0.55f, 0.65f, 0.78f, 1.0f, 1.0f, win_w, win_h);
    draw_ui_text("Hamza Bellouch (@hamzabellouch)", val_x, row_start_y, 12.5f, 0.95f, 0.96f, 0.98f, 1.0f, 1.0f, win_w, win_h);

    // Row 1: Contact
    draw_ui_text("Contact:", label_x, row_start_y + row_gap, 12.5f, 0.55f, 0.65f, 0.78f, 1.0f, 1.0f, win_w, win_h);
    draw_ui_text("hamzabellouchcontact@gmail.com", val_x, row_start_y + row_gap, 12.5f, 0.95f, 0.96f, 0.98f, 1.0f, 1.0f, win_w, win_h);

    // Row 2: GitHub
    draw_ui_text("GitHub:", label_x, row_start_y + row_gap * 2, 12.5f, 0.55f, 0.65f, 0.78f, 1.0f, 1.0f, win_w, win_h);
    draw_ui_text("https://github.com/hamzabellouch/vmp", val_x, row_start_y + row_gap * 2, 12.5f, 0.0f, 0.82f, 1.0f, 1.0f, 1.0f, win_w, win_h);

    // Row 3: Engine
    draw_ui_text("Architecture:", label_x, row_start_y + row_gap * 3, 12.5f, 0.55f, 0.65f, 0.78f, 1.0f, 1.0f, win_w, win_h);
    draw_ui_text("C++, Modern OpenGL 3.3 Core, Hardware Acceleration", val_x, row_start_y + row_gap * 3, 12.5f, 0.85f, 0.88f, 0.92f, 1.0f, 1.0f, win_w, win_h);

    // Row 4: Playback
    draw_ui_text("Playback:", label_x, row_start_y + row_gap * 4, 12.5f, 0.55f, 0.65f, 0.78f, 1.0f, 1.0f, win_w, win_h);
    draw_ui_text("4K / 8K / 16K, Microsecond A/V Sync, Zero Frame Drops", val_x, row_start_y + row_gap * 4, 12.5f, 0.85f, 0.88f, 0.92f, 1.0f, 1.0f, win_w, win_h);

    // Bottom separator
    draw_ui_rect(card_x + 24.0f, card_y + card_h - 58.0f, card_w - 48.0f, 1.0f, 0.16f, 0.20f, 0.28f, 0.80f, 1.0f, win_w, win_h);

    // Bottom buttons (capsule shape, right-aligned side by side)
    float cl_w = 90.0f;
    float cl_h = 34.0f;
    float cl_x = card_x + card_w - cl_w - 24.0f;
    float cl_y = card_y + card_h - 46.0f;
    float cl_r = cl_h * 0.5f;
    bool cl_hover = (mouse_x >= cl_x && mouse_x <= cl_x + cl_w && mouse_y >= cl_y && mouse_y <= cl_y + cl_h);

    if (cl_hover) {
        draw_ui_rounded_rect(cl_x, cl_y, cl_w, cl_h, cl_r, 0.35f, 0.40f, 0.48f, 0.95f, 1.0f, win_w, win_h);
        float tw = get_text_width("Close", 13.0f);
        draw_ui_text("Close", cl_x + (cl_w - tw) / 2.0f, cl_y + 11.0f, 13.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, win_w, win_h);
    } else {
        draw_ui_rounded_rect(cl_x, cl_y, cl_w, cl_h, cl_r, 0.20f, 0.24f, 0.32f, 0.80f, 1.0f, win_w, win_h);
        float tw = get_text_width("Close", 13.0f);
        draw_ui_text("Close", cl_x + (cl_w - tw) / 2.0f, cl_y + 11.0f, 13.0f, 0.85f, 0.88f, 0.92f, 1.0f, 1.0f, win_w, win_h);
    }

    float gh_w = 166.0f;
    float gh_h = 34.0f;
    float gh_x = cl_x - gh_w - 12.0f;
    float gh_y = cl_y;
    float gh_r = gh_h * 0.5f;
    bool gh_hover = (mouse_x >= gh_x && mouse_x <= gh_x + gh_w && mouse_y >= gh_y && mouse_y <= gh_y + gh_h);

    if (gh_hover) {
        draw_ui_rounded_rect(gh_x, gh_y, gh_w, gh_h, gh_r, 0.0f, 0.78f, 1.0f, 0.95f, 1.0f, win_w, win_h);
        float tw = get_text_width("GitHub Repository", 12.0f);
        draw_ui_text("GitHub Repository", gh_x + (gh_w - tw) / 2.0f, gh_y + 11.0f, 12.0f, 0.02f, 0.06f, 0.12f, 1.0f, 1.0f, win_w, win_h);
    } else {
        draw_ui_rounded_rect(gh_x, gh_y, gh_w, gh_h, gh_r, 0.0f, 0.55f, 0.85f, 0.25f, 1.0f, win_w, win_h);
        draw_ui_rounded_rect(gh_x + 1.0f, gh_y + 1.0f, gh_w - 2.0f, gh_h - 2.0f, gh_r - 1.0f, 0.10f, 0.14f, 0.20f, 0.95f, 1.0f, win_w, win_h);
        float tw = get_text_width("GitHub Repository", 12.0f);
        draw_ui_text("GitHub Repository", gh_x + (gh_w - tw) / 2.0f, gh_y + 11.0f, 12.0f, 0.0f, 0.85f, 1.0f, 0.95f, 1.0f, win_w, win_h);
    }
}

int ShaderRenderer::hit_test_about_dialog(int win_w, int win_h, double mouse_x, double mouse_y) {
    if (win_w <= 0 || win_h <= 0) return 0;

    float card_w = std::min(static_cast<float>(win_w) - 30.0f, 600.0f);
    float card_h = std::min(static_cast<float>(win_h) - 30.0f, 316.0f);
    float card_x = (static_cast<float>(win_w) - card_w) / 2.0f;
    float card_y = (static_cast<float>(win_h) - card_h) / 2.0f;

    // Check Close [X] button at top-right
    float close_sz = 24.0f;
    float close_x = card_x + card_w - close_sz - 8.0f;
    float close_y = card_y + 7.0f;
    if (mouse_x >= close_x && mouse_x <= close_x + close_sz && mouse_y >= close_y && mouse_y <= close_y + close_sz) {
        return 1; // Close
    }

    // Check [Close] button at bottom-right
    float cl_w = 90.0f;
    float cl_h = 34.0f;
    float cl_x = card_x + card_w - cl_w - 24.0f;
    float cl_y = card_y + card_h - 46.0f;
    if (mouse_x >= cl_x && mouse_x <= cl_x + cl_w && mouse_y >= cl_y && mouse_y <= cl_y + cl_h) {
        return 1; // Close
    }

    // Check [GitHub Repository] button next to Close
    float gh_w = 166.0f;
    float gh_h = 34.0f;
    float gh_x = cl_x - gh_w - 12.0f;
    float gh_y = cl_y;
    if (mouse_x >= gh_x && mouse_x <= gh_x + gh_w && mouse_y >= gh_y && mouse_y <= gh_y + gh_h) {
        return 2; // GitHub
    }

    // Check GitHub link row
    float val_x = card_x + 115.0f;
    float row_start_y = card_y + 122.0f;
    float row_gap = 25.0f;
    float link_y = row_start_y + row_gap * 2;
    if (mouse_x >= val_x && mouse_x <= val_x + 320.0f && mouse_y >= link_y - 2.0f && mouse_y <= link_y + 18.0f) {
        return 2; // GitHub
    }

    // Inside card area
    if (mouse_x >= card_x && mouse_x <= card_x + card_w && mouse_y >= card_y && mouse_y <= card_y + card_h) {
        return 0; // Inside dialog
    }

    // Outside card (backdrop)
    return -1; // Dismiss
}

void ShaderRenderer::render_network_dialog(int win_w, int win_h, double mouse_x, double mouse_y,
                                          const std::string& input_url, bool is_input_focused,
                                          bool show_more_options, double time_now) {
    if (win_w <= 0 || win_h <= 0) return;

    // Translucent dark backdrop overlay
    draw_ui_rect(0.0f, 0.0f, static_cast<float>(win_w), static_cast<float>(win_h), 0.0f, 0.0f, 0.0f, 0.72f, 1.0f, win_w, win_h);

    float card_w = std::min(static_cast<float>(win_w) - 30.0f, 620.0f);
    float card_h = std::min(static_cast<float>(win_h) - 30.0f, 410.0f);
    float card_x = (static_cast<float>(win_w) - card_w) / 2.0f;
    float card_y = (static_cast<float>(win_h) - card_h) / 2.0f;

    // Card outer border & body
    draw_ui_rounded_rect(card_x - 1.5f, card_y - 1.5f, card_w + 3.0f, card_h + 3.0f, 9.0f, 0.22f, 0.26f, 0.35f, 0.85f, 1.0f, win_w, win_h);
    draw_ui_rounded_rect(card_x, card_y, card_w, card_h, 8.0f, 0.11f, 0.13f, 0.17f, 0.99f, 1.0f, win_w, win_h);

    // Titlebar (36px height)
    draw_ui_rounded_rect(card_x, card_y, card_w, 36.0f, 8.0f, 0.14f, 0.17f, 0.23f, 1.0f, 1.0f, win_w, win_h);
    draw_ui_rect(card_x, card_y + 24.0f, card_w, 12.0f, 0.14f, 0.17f, 0.23f, 1.0f, 1.0f, win_w, win_h);
    draw_ui_rect(card_x, card_y + 36.0f, card_w, 1.0f, 0.20f, 0.24f, 0.32f, 0.80f, 1.0f, win_w, win_h);

    // VLC Cone / Media orange accent dot & Title
    draw_ui_circle(card_x + 20.0f, card_y + 18.0f, 4.0f, 1.0f, 0.52f, 0.05f, 1.0f, 1.0f, win_w, win_h);
    draw_ui_text("Open Network Stream / Playlist", card_x + 32.0f, card_y + 11.0f, 13.5f, 0.95f, 0.96f, 0.98f, 1.0f, 1.0f, win_w, win_h);

    // Close button [X] at top-right
    float close_sz = 22.0f;
    float close_x = card_x + card_w - close_sz - 8.0f;
    float close_y = card_y + 7.0f;
    bool close_hover = (mouse_x >= close_x && mouse_x <= close_x + close_sz && mouse_y >= close_y && mouse_y <= close_y + close_sz);
    if (close_hover) {
        draw_ui_rounded_rect(close_x, close_y, close_sz, close_sz, 5.0f, 0.85f, 0.22f, 0.28f, 0.90f, 1.0f, win_w, win_h);
        float x_w = get_text_width("X", 10.5f);
        draw_ui_text("X", close_x + (close_sz - x_w) / 2.0f, close_y + 6.0f, 10.5f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, win_w, win_h);
    } else {
        draw_ui_rounded_rect(close_x, close_y, close_sz, close_sz, 5.0f, 0.20f, 0.24f, 0.32f, 0.60f, 1.0f, win_w, win_h);
        float x_w = get_text_width("X", 10.5f);
        draw_ui_text("X", close_x + (close_sz - x_w) / 2.0f, close_y + 6.0f, 10.5f, 0.70f, 0.75f, 0.85f, 0.90f, 1.0f, win_w, win_h);
    }

    // Content: Group Box "Network Protocol & Playlists" (Clean & Direct)
    float pad = 18.0f;
    float group_x = card_x + pad;
    float group_w = card_w - pad * 2.0f;
    float group_y = card_y + 48.0f;
    float group_h = 295.0f;

    // Group box border & body
    draw_ui_rounded_rect(group_x - 1.0f, group_y - 1.0f, group_w + 2.0f, group_h + 2.0f, 7.0f, 0.20f, 0.25f, 0.33f, 0.75f, 1.0f, win_w, win_h);
    draw_ui_rounded_rect(group_x, group_y, group_w, group_h, 6.0f, 0.08f, 0.10f, 0.14f, 0.98f, 1.0f, win_w, win_h);

    // Group Title Header
    draw_ui_circle(group_x + 16.0f, group_y + 18.0f, 3.0f, 0.0f, 0.80f, 1.0f, 1.0f, 1.0f, win_w, win_h);
    draw_ui_text("Network Protocol & Playlists", group_x + 25.0f, group_y + 11.0f, 12.5f, 0.95f, 0.96f, 0.98f, 1.0f, 1.0f, win_w, win_h);
    draw_ui_rect(group_x + 12.0f, group_y + 32.0f, group_w - 24.0f, 1.0f, 0.18f, 0.22f, 0.29f, 0.75f, 1.0f, win_w, win_h);

    // Subtitle
    draw_ui_text("Please enter a network URL or playlist (.m3u, .m3u8, rtsp, http):", group_x + 16.0f, group_y + 44.0f, 12.0f, 0.78f, 0.82f, 0.88f, 1.0f, 1.0f, win_w, win_h);

    // URL Input Field
    float in_x = group_x + 16.0f;
    float in_y = group_y + 66.0f;
    float in_w = group_w - 32.0f;
    float in_h = 32.0f;

    if (is_input_focused) {
        draw_ui_rounded_rect(in_x - 1.5f, in_y - 1.5f, in_w + 3.0f, in_h + 3.0f, 5.0f, 0.20f, 0.58f, 0.98f, 0.85f, 1.0f, win_w, win_h);
    } else {
        draw_ui_rounded_rect(in_x - 1.0f, in_y - 1.0f, in_w + 2.0f, in_h + 2.0f, 5.0f, 0.22f, 0.26f, 0.35f, 0.85f, 1.0f, win_w, win_h);
    }
    draw_ui_rounded_rect(in_x, in_y, in_w, in_h, 4.0f, 0.05f, 0.07f, 0.10f, 1.0f, 1.0f, win_w, win_h);

    // Dropdown arrow at right of input box
    float drop_w = 26.0f;
    float drop_x = in_x + in_w - drop_w;
    draw_ui_rect(drop_x, in_y + 4.0f, 1.0f, in_h - 8.0f, 0.20f, 0.24f, 0.32f, 0.80f, 1.0f, win_w, win_h);
    draw_ui_text("v", drop_x + 9.0f, in_y + 9.0f, 9.5f, 0.65f, 0.70f, 0.78f, 1.0f, 1.0f, win_w, win_h);

    // Display URL text inside input
    float text_area_w = in_w - drop_w - 18.0f;
    std::string disp_url = input_url;
    while (!disp_url.empty() && get_text_width(disp_url, 12.0f) > text_area_w) {
        disp_url.erase(0, 1);
    }

    if (!disp_url.empty()) {
        draw_ui_text(disp_url, in_x + 10.0f, in_y + 8.0f, 12.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, win_w, win_h);
    } else if (!is_input_focused) {
        draw_ui_text("e.g. https://iptv-org.github.io/iptv/index.m3u", in_x + 10.0f, in_y + 8.0f, 12.0f, 0.35f, 0.40f, 0.48f, 0.85f, 1.0f, win_w, win_h);
    }

    // Blinking cursor
    if (is_input_focused) {
        float cur_offset = disp_url.empty() ? 0.0f : get_text_width(disp_url, 12.0f);
        float cursor_x = in_x + 10.0f + cur_offset;
        bool cursor_visible = (static_cast<int>(time_now * 2.2) % 2 == 0);
        if (cursor_visible) {
            draw_ui_rect(cursor_x + 1.0f, in_y + 6.0f, 1.5f, in_h - 12.0f, 0.25f, 0.75f, 1.0f, 1.0f, 1.0f, win_w, win_h);
        }
    }

    // Example URLs list (featuring IPTV M3U Playlist + VLC standard examples)
    static const std::vector<std::string> examples = {
        "https://iptv-org.github.io/iptv/index.m3u",
        "http://www.example.com/stream.avi",
        "rtp://@:1234",
        "rtsp://server.example.org:8080/test.sdp",
        "http://www.youtube.com/watch?v=gg64x"
    };

    float ex_y = in_y + in_h + 16.0f;
    float ex_row_h = 24.0f;
    for (size_t i = 0; i < examples.size(); i++) {
        float row_y = ex_y + static_cast<float>(i) * ex_row_h;
        bool row_hover = (mouse_x >= in_x && mouse_x <= in_x + in_w && mouse_y >= row_y - 2.0f && mouse_y <= row_y + ex_row_h - 2.0f);
        if (row_hover) {
            draw_ui_rounded_rect(in_x, row_y - 2.0f, in_w, ex_row_h, 4.0f, 0.16f, 0.22f, 0.32f, 0.60f, 1.0f, win_w, win_h);
            draw_ui_circle(in_x + 10.0f, row_y + 9.0f, 2.5f, 0.0f, 0.85f, 1.0f, 1.0f, 1.0f, win_w, win_h);
            draw_ui_text(examples[i], in_x + 20.0f, row_y + 2.0f, 11.5f, 0.15f, 0.85f, 1.0f, 1.0f, 1.0f, win_w, win_h);
        } else {
            draw_ui_circle(in_x + 10.0f, row_y + 9.0f, 2.0f, 0.45f, 0.52f, 0.62f, 0.80f, 1.0f, win_w, win_h);
            draw_ui_text(examples[i], in_x + 20.0f, row_y + 2.0f, 11.5f, 0.55f, 0.62f, 0.72f, 0.90f, 1.0f, win_w, win_h);
        }
    }

    // Bottom Separator
    float bot_sep_y = card_y + card_h - 48.0f;
    draw_ui_rect(card_x + 14.0f, bot_sep_y, card_w - 28.0f, 1.0f, 0.18f, 0.22f, 0.29f, 0.80f, 1.0f, win_w, win_h);

    // Checkbox: [ ] Show more options
    float cb_x = card_x + 20.0f;
    float cb_y = card_y + card_h - 35.0f;
    float cb_sz = 14.0f;
    bool cb_hover = (mouse_x >= cb_x && mouse_x <= cb_x + 160.0f && mouse_y >= cb_y - 4.0f && mouse_y <= cb_y + 18.0f);

    draw_ui_rounded_rect(cb_x, cb_y, cb_sz, cb_sz, 3.0f, 0.07f, 0.09f, 0.13f, 1.0f, 1.0f, win_w, win_h);
    if (cb_hover) {
        draw_ui_rounded_rect(cb_x - 1.0f, cb_y - 1.0f, cb_sz + 2.0f, cb_sz + 2.0f, 3.0f, 0.0f, 0.80f, 1.0f, 0.85f, 1.0f, win_w, win_h);
        draw_ui_rounded_rect(cb_x, cb_y, cb_sz, cb_sz, 2.5f, 0.07f, 0.09f, 0.13f, 1.0f, 1.0f, win_w, win_h);
    } else {
        draw_ui_rounded_rect(cb_x - 1.0f, cb_y - 1.0f, cb_sz + 2.0f, cb_sz + 2.0f, 3.0f, 0.30f, 0.36f, 0.46f, 0.75f, 1.0f, win_w, win_h);
        draw_ui_rounded_rect(cb_x, cb_y, cb_sz, cb_sz, 2.5f, 0.07f, 0.09f, 0.13f, 1.0f, 1.0f, win_w, win_h);
    }
    if (show_more_options) {
        draw_ui_rounded_rect(cb_x + 3.0f, cb_y + 3.0f, cb_sz - 6.0f, cb_sz - 6.0f, 1.5f, 0.0f, 0.80f, 1.0f, 1.0f, 1.0f, win_w, win_h);
    }
    draw_ui_text("Show more options", cb_x + cb_sz + 8.0f, cb_y, 11.5f, cb_hover ? 0.95f : 0.72f, cb_hover ? 0.98f : 0.76f, cb_hover ? 1.0f : 0.84f, 1.0f, 1.0f, win_w, win_h);

    // Cancel Button
    float cancel_w = 80.0f;
    float cancel_h = 30.0f;
    float cancel_x = card_x + card_w - cancel_w - 20.0f;
    float cancel_y = card_y + card_h - 39.0f;
    bool cancel_hover = (mouse_x >= cancel_x && mouse_x <= cancel_x + cancel_w && mouse_y >= cancel_y && mouse_y <= cancel_y + cancel_h);

    if (cancel_hover) {
        draw_ui_rounded_rect(cancel_x, cancel_y, cancel_w, cancel_h, 5.0f, 0.28f, 0.34f, 0.42f, 0.95f, 1.0f, win_w, win_h);
        float tw = get_text_width("Cancel", 12.0f);
        draw_ui_text("Cancel", cancel_x + (cancel_w - tw) / 2.0f, cancel_y + 8.0f, 12.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, win_w, win_h);
    } else {
        draw_ui_rounded_rect(cancel_x - 1.0f, cancel_y - 1.0f, cancel_w + 2.0f, cancel_h + 2.0f, 5.5f, 0.24f, 0.28f, 0.36f, 0.75f, 1.0f, win_w, win_h);
        draw_ui_rounded_rect(cancel_x, cancel_y, cancel_w, cancel_h, 5.0f, 0.16f, 0.19f, 0.25f, 0.90f, 1.0f, win_w, win_h);
        float tw = get_text_width("Cancel", 12.0f);
        draw_ui_text("Cancel", cancel_x + (cancel_w - tw) / 2.0f, cancel_y + 8.0f, 12.0f, 0.85f, 0.88f, 0.92f, 1.0f, 1.0f, win_w, win_h);
    }

    // Play [v] Button
    float play_w = 92.0f;
    float play_h = 30.0f;
    float play_x = cancel_x - play_w - 10.0f;
    float play_y = cancel_y;
    bool play_hover = (mouse_x >= play_x && mouse_x <= play_x + play_w && mouse_y >= play_y && mouse_y <= play_y + play_h);

    if (play_hover) {
        draw_ui_rounded_rect(play_x, play_y, play_w, play_h, 5.0f, 1.0f, 0.55f, 0.05f, 0.95f, 1.0f, win_w, win_h);
        draw_ui_rect(play_x + play_w - 22.0f, play_y + 5.0f, 1.0f, play_h - 10.0f, 1.0f, 1.0f, 1.0f, 0.35f, 1.0f, win_w, win_h);
        draw_ui_text("Play", play_x + 14.0f, play_y + 8.0f, 12.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, win_w, win_h);
        draw_ui_text("v", play_x + play_w - 15.0f, play_y + 8.0f, 9.5f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, win_w, win_h);
    } else {
        draw_ui_rounded_rect(play_x - 1.0f, play_y - 1.0f, play_w + 2.0f, play_h + 2.0f, 5.5f, 1.0f, 0.55f, 0.05f, 0.50f, 1.0f, win_w, win_h);
        draw_ui_rounded_rect(play_x, play_y, play_w, play_h, 5.0f, 0.16f, 0.20f, 0.28f, 0.95f, 1.0f, win_w, win_h);
        draw_ui_rect(play_x + play_w - 22.0f, play_y + 5.0f, 1.0f, play_h - 10.0f, 0.30f, 0.40f, 0.55f, 0.50f, 1.0f, win_w, win_h);
        draw_ui_text("Play", play_x + 14.0f, play_y + 8.0f, 12.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, win_w, win_h);
        draw_ui_text("v", play_x + play_w - 15.0f, play_y + 8.0f, 9.5f, 0.85f, 0.88f, 0.95f, 1.0f, 1.0f, win_w, win_h);
    }
}

int ShaderRenderer::hit_test_network_dialog(int win_w, int win_h, double mouse_x, double mouse_y) {
    if (win_w <= 0 || win_h <= 0) return 0;

    float card_w = std::min(static_cast<float>(win_w) - 30.0f, 620.0f);
    float card_h = std::min(static_cast<float>(win_h) - 30.0f, 410.0f);
    float card_x = (static_cast<float>(win_w) - card_w) / 2.0f;
    float card_y = (static_cast<float>(win_h) - card_h) / 2.0f;

    // Close button [X]
    float close_sz = 22.0f;
    float close_x = card_x + card_w - close_sz - 8.0f;
    float close_y = card_y + 7.0f;
    if (mouse_x >= close_x && mouse_x <= close_x + close_sz && mouse_y >= close_y && mouse_y <= close_y + close_sz) {
        return 2; // Close / Cancel
    }

    // Input box
    float pad = 18.0f;
    float group_x = card_x + pad;
    float group_w = card_w - pad * 2.0f;
    float group_y = card_y + 48.0f;
    float in_x = group_x + 16.0f;
    float in_y = group_y + 66.0f;
    float in_w = group_w - 32.0f;
    float in_h = 32.0f;
    if (mouse_x >= in_x && mouse_x <= in_x + in_w && mouse_y >= in_y && mouse_y <= in_y + in_h) {
        return 3; // Focus input box
    }

    // Example URLs
    float ex_y = in_y + in_h + 16.0f;
    float ex_row_h = 24.0f;
    for (int i = 0; i < 5; i++) {
        float row_y = ex_y + static_cast<float>(i) * ex_row_h;
        if (mouse_x >= in_x && mouse_x <= in_x + in_w && mouse_y >= row_y - 2.0f && mouse_y <= row_y + ex_row_h - 2.0f) {
            return 10 + i; // Clicked example i
        }
    }

    // Checkbox "Show more options"
    float cb_x = card_x + 20.0f;
    float cb_y = card_y + card_h - 35.0f;
    if (mouse_x >= cb_x && mouse_x <= cb_x + 160.0f && mouse_y >= cb_y - 4.0f && mouse_y <= cb_y + 18.0f) {
        return 4; // Toggle checkbox
    }

    // Cancel Button
    float cancel_w = 80.0f;
    float cancel_h = 30.0f;
    float cancel_x = card_x + card_w - cancel_w - 20.0f;
    float cancel_y = card_y + card_h - 39.0f;
    if (mouse_x >= cancel_x && mouse_x <= cancel_x + cancel_w && mouse_y >= cancel_y && mouse_y <= cancel_y + cancel_h) {
        return 2; // Cancel
    }

    // Play Button
    float play_w = 92.0f;
    float play_h = 30.0f;
    float play_x = cancel_x - play_w - 10.0f;
    float play_y = cancel_y;
    if (mouse_x >= play_x && mouse_x <= play_x + play_w && mouse_y >= play_y && mouse_y <= play_y + play_h) {
        return 1; // Play
    }

    // Inside card area
    if (mouse_x >= card_x && mouse_x <= card_x + card_w && mouse_y >= card_y && mouse_y <= card_y + card_h) {
        return 0; // Inside dialog
    }

    // Outside card (backdrop)
    return -1; // Dismiss
}

bool ShaderRenderer::hit_test_playlist_button(int win_w, int win_h, double mouse_x, double mouse_y, bool show_quality_btn) {
    if (win_w <= 0 || win_h <= 0) return false;
    float center_y = static_cast<float>(win_h) - 40.0f;
    float icon_size = 26.0f;
    float fs_x = static_cast<float>(win_w) - 42.0f;
    float q_btn_w = 68.0f;
    float q_btn_x = fs_x - q_btn_w - 8.0f;
    float pl_btn_x = show_quality_btn ? (q_btn_x - icon_size - 10.0f) : (fs_x - icon_size - 12.0f);
    float pl_btn_y = center_y - (icon_size / 2.0f);
    return (mouse_x >= pl_btn_x - 6.0f && mouse_x <= pl_btn_x + icon_size + 6.0f &&
            mouse_y >= pl_btn_y - 6.0f && mouse_y <= pl_btn_y + icon_size + 6.0f);
}

bool ShaderRenderer::hit_test_quality_button(int win_w, int win_h, double mouse_x, double mouse_y) {
    if (win_w <= 0 || win_h <= 0) return false;
    float center_y = static_cast<float>(win_h) - 40.0f;
    float fs_x = static_cast<float>(win_w) - 42.0f;
    float q_btn_w = 68.0f;
    float q_btn_h = 24.0f;
    float q_btn_x = fs_x - q_btn_w - 8.0f;
    float q_btn_y = center_y - (q_btn_h / 2.0f);
    return (mouse_x >= q_btn_x - 4.0f && mouse_x <= q_btn_x + q_btn_w + 4.0f &&
            mouse_y >= q_btn_y - 4.0f && mouse_y <= q_btn_y + q_btn_h + 4.0f);
}

void ShaderRenderer::render_quality_menu(int win_w, int win_h, double mouse_x, double mouse_y,
                                        const std::vector<std::string>& options, int selected_idx) {
    if (win_w <= 0 || win_h <= 0 || options.empty()) return;

    float center_y = static_cast<float>(win_h) - 40.0f;
    float fs_x = static_cast<float>(win_w) - 42.0f;
    float q_btn_w = 68.0f;
    float q_btn_h = 24.0f;
    float q_btn_x = fs_x - q_btn_w - 8.0f;
    float q_btn_y = center_y - (q_btn_h / 2.0f);

    float menu_w = 210.0f;
    float item_h = 28.0f;
    float header_h = 32.0f;
    float menu_h = header_h + options.size() * item_h + 10.0f;
    float menu_x = std::max(10.0f, q_btn_x + (q_btn_w / 2.0f) - (menu_w / 2.0f));
    if (menu_x + menu_w > static_cast<float>(win_w) - 10.0f) {
        menu_x = static_cast<float>(win_w) - menu_w - 10.0f;
    }
    float menu_y = std::max(kMenuBarHeight + 8.0f, q_btn_y - menu_h - 10.0f);

    // Outer subtle cyan border
    draw_ui_rounded_rect(menu_x, menu_y, menu_w, menu_h, 8.0f, 0.0f, 0.85f, 1.0f, 0.35f, 1.0f, win_w, win_h);
    // Dark glass body
    draw_ui_rounded_rect(menu_x + 1.0f, menu_y + 1.0f, menu_w - 2.0f, menu_h - 2.0f, 7.0f,
                         0.04f, 0.07f, 0.14f, 0.96f, 1.0f, win_w, win_h);

    // Header: "Video Quality / جودة الفيديو"
    std::string header_title = "جودة الفيديو • Quality";
    float hdr_text_w = get_text_width(header_title, 12.0f);
    float hdr_x = menu_x + (menu_w - hdr_text_w) / 2.0f;
    draw_ui_text(header_title, hdr_x, menu_y + 8.0f, 12.0f, 0.0f, 0.85f, 1.0f, 1.0f, 1.0f, win_w, win_h);

    // Separator line
    draw_ui_rect(menu_x + 8.0f, menu_y + header_h, menu_w - 16.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.15f, 1.0f, win_w, win_h);

    // Options list
    for (size_t i = 0; i < options.size(); i++) {
        float item_y = menu_y + header_h + 5.0f + static_cast<float>(i) * item_h;
        bool is_hover = (mouse_x >= menu_x + 6.0f && mouse_x <= menu_x + menu_w - 6.0f &&
                         mouse_y >= item_y && mouse_y < item_y + item_h);
        bool is_selected = (static_cast<int>(i) == selected_idx);

        if (is_selected) {
            // Active selection highlight
            draw_ui_rounded_rect(menu_x + 6.0f, item_y, menu_w - 12.0f, item_h - 2.0f, 5.0f,
                                 0.0f, 0.85f, 1.0f, 0.25f, 1.0f, win_w, win_h);
            // Glowing cyan indicator dot
            draw_ui_circle(menu_x + 18.0f, item_y + (item_h - 2.0f) / 2.0f, 3.5f,
                           0.0f, 0.88f, 1.0f, 1.0f, 1.0f, win_w, win_h);
            draw_ui_text(options[i], menu_x + 28.0f, item_y + 6.0f, 13.0f,
                         0.0f, 0.90f, 1.0f, 1.0f, 1.0f, win_w, win_h);
        } else if (is_hover) {
            // Hover highlight
            draw_ui_rounded_rect(menu_x + 6.0f, item_y, menu_w - 12.0f, item_h - 2.0f, 5.0f,
                                 1.0f, 1.0f, 1.0f, 0.10f, 1.0f, win_w, win_h);
            draw_ui_text(options[i], menu_x + 28.0f, item_y + 6.0f, 13.0f,
                         1.0f, 1.0f, 1.0f, 1.0f, 1.0f, win_w, win_h);
        } else {
            draw_ui_text(options[i], menu_x + 28.0f, item_y + 6.0f, 13.0f,
                         0.85f, 0.88f, 0.92f, 0.85f, 1.0f, win_w, win_h);
        }
    }
}

int ShaderRenderer::hit_test_quality_menu(int win_w, int win_h, double mouse_x, double mouse_y, size_t options_count) {
    if (win_w <= 0 || win_h <= 0 || options_count == 0) return -1;

    float center_y = static_cast<float>(win_h) - 40.0f;
    float fs_x = static_cast<float>(win_w) - 42.0f;
    float q_btn_w = 68.0f;
    float q_btn_h = 24.0f;
    float q_btn_x = fs_x - q_btn_w - 8.0f;
    float q_btn_y = center_y - (q_btn_h / 2.0f);

    float menu_w = 210.0f;
    float item_h = 28.0f;
    float header_h = 32.0f;
    float menu_h = header_h + options_count * item_h + 10.0f;
    float menu_x = std::max(10.0f, q_btn_x + (q_btn_w / 2.0f) - (menu_w / 2.0f));
    if (menu_x + menu_w > static_cast<float>(win_w) - 10.0f) {
        menu_x = static_cast<float>(win_w) - menu_w - 10.0f;
    }
    float menu_y = std::max(kMenuBarHeight + 8.0f, q_btn_y - menu_h - 10.0f);

    if (mouse_x < menu_x + 6.0f || mouse_x > menu_x + menu_w - 6.0f) return -1;
    for (size_t i = 0; i < options_count; i++) {
        float item_y = menu_y + header_h + 5.0f + static_cast<float>(i) * item_h;
        if (mouse_y >= item_y && mouse_y < item_y + item_h) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

bool ShaderRenderer::is_mouse_inside_quality_menu(int win_w, int win_h, double mouse_x, double mouse_y, size_t options_count) {
    if (win_w <= 0 || win_h <= 0 || options_count == 0) return false;

    float center_y = static_cast<float>(win_h) - 40.0f;
    float fs_x = static_cast<float>(win_w) - 42.0f;
    float q_btn_w = 68.0f;
    float q_btn_h = 24.0f;
    float q_btn_x = fs_x - q_btn_w - 8.0f;
    float q_btn_y = center_y - (q_btn_h / 2.0f);

    float menu_w = 210.0f;
    float item_h = 28.0f;
    float header_h = 32.0f;
    float menu_h = header_h + options_count * item_h + 10.0f;
    float menu_x = std::max(10.0f, q_btn_x + (q_btn_w / 2.0f) - (menu_w / 2.0f));
    if (menu_x + menu_w > static_cast<float>(win_w) - 10.0f) {
        menu_x = static_cast<float>(win_w) - menu_w - 10.0f;
    }
    float menu_y = std::max(kMenuBarHeight + 8.0f, q_btn_y - menu_h - 10.0f);

    return (mouse_x >= menu_x && mouse_x <= menu_x + menu_w &&
            mouse_y >= menu_y && mouse_y <= menu_y + menu_h);
}

void ShaderRenderer::render_playlist_panel(int win_w, int win_h, double mouse_x, double mouse_y,
                                          const std::vector<PlaylistChannel>& channels, int active_channel_idx,
                                          float scroll_y, const std::string& filter_query, bool is_search_focused,
                                          bool is_fullscreen) {
    if (win_w <= 0 || win_h <= 0 || channels.empty()) return;

    float panel_w = std::min(360.0f, static_cast<float>(win_w) * 0.42f);
    float panel_y = is_fullscreen ? 14.0f : (kMenuBarHeight + 6.0f);
    float panel_h = static_cast<float>(win_h) - panel_y - 52.0f;
    float panel_x = static_cast<float>(win_w) - panel_w - 12.0f;

    std::vector<size_t> filtered_indices;
    std::string query_lower = filter_query;
    for (char& c : query_lower) c = std::tolower(c);

    for (size_t i = 0; i < channels.size(); i++) {
        if (query_lower.empty()) {
            filtered_indices.push_back(i);
        } else {
            std::string name_lower = channels[i].name;
            for (char& c : name_lower) c = std::tolower(c);
            std::string group_lower = channels[i].group;
            for (char& c : group_lower) c = std::tolower(c);
            if (name_lower.find(query_lower) != std::string::npos || group_lower.find(query_lower) != std::string::npos) {
                filtered_indices.push_back(i);
            }
        }
    }

    // Outer glow border & panel body
    draw_ui_rounded_rect(panel_x - 1.5f, panel_y - 1.5f, panel_w + 3.0f, panel_h + 3.0f, 10.0f, 0.0f, 0.75f, 1.0f, 0.35f, 1.0f, win_w, win_h);
    draw_ui_rounded_rect(panel_x, panel_y, panel_w, panel_h, 9.0f, 0.07f, 0.09f, 0.14f, 0.96f, 1.0f, win_w, win_h);

    // Header bar (40px)
    float hdr_h = 40.0f;
    draw_ui_rounded_rect(panel_x, panel_y, panel_w, hdr_h, 9.0f, 0.12f, 0.15f, 0.22f, 1.0f, 1.0f, win_w, win_h);
    draw_ui_rect(panel_x, panel_y + 28.0f, panel_w, 12.0f, 0.12f, 0.15f, 0.22f, 1.0f, 1.0f, win_w, win_h);
    draw_ui_rect(panel_x, panel_y + hdr_h, panel_w, 1.0f, 0.20f, 0.26f, 0.36f, 0.85f, 1.0f, win_w, win_h);

    // Header Title: "Playlist (count)"
    std::string title_str = "Playlist (" + std::to_string(filtered_indices.size()) + ")";
    draw_ui_circle(panel_x + 18.0f, panel_y + 20.0f, 3.5f, 0.0f, 0.85f, 1.0f, 1.0f, 1.0f, win_w, win_h);
    draw_ui_text(title_str, panel_x + 28.0f, panel_y + 13.0f, 13.5f, 0.95f, 0.96f, 0.98f, 1.0f, 1.0f, win_w, win_h);

    // Close button [X] at top-right
    float close_sz = 22.0f;
    float close_x = panel_x + panel_w - close_sz - 10.0f;
    float close_y = panel_y + 9.0f;
    bool close_hover = (mouse_x >= close_x && mouse_x <= close_x + close_sz && mouse_y >= close_y && mouse_y <= close_y + close_sz);
    if (close_hover) {
        draw_ui_rounded_rect(close_x, close_y, close_sz, close_sz, 4.0f, 0.85f, 0.22f, 0.28f, 0.90f, 1.0f, win_w, win_h);
        float tw = get_text_width("X", 10.0f);
        draw_ui_text("X", close_x + (close_sz - tw) / 2.0f, close_y + 6.0f, 10.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, win_w, win_h);
    } else {
        draw_ui_rounded_rect(close_x, close_y, close_sz, close_sz, 4.0f, 0.20f, 0.24f, 0.32f, 0.60f, 1.0f, win_w, win_h);
        float tw = get_text_width("X", 10.0f);
        draw_ui_text("X", close_x + (close_sz - tw) / 2.0f, close_y + 6.0f, 10.0f, 0.70f, 0.75f, 0.85f, 0.90f, 1.0f, win_w, win_h);
    }

    // Search / Filter input bar
    float search_y = panel_y + hdr_h + 8.0f;
    float search_h = 28.0f;
    float search_x = panel_x + 12.0f;
    float search_w = panel_w - 24.0f;

    if (is_search_focused) {
        draw_ui_rounded_rect(search_x - 1.0f, search_y - 1.0f, search_w + 2.0f, search_h + 2.0f, 5.0f, 0.0f, 0.80f, 1.0f, 0.85f, 1.0f, win_w, win_h);
    } else {
        draw_ui_rounded_rect(search_x - 1.0f, search_y - 1.0f, search_w + 2.0f, search_h + 2.0f, 5.0f, 0.22f, 0.28f, 0.38f, 0.75f, 1.0f, win_w, win_h);
    }
    draw_ui_rounded_rect(search_x, search_y, search_w, search_h, 4.0f, 0.05f, 0.07f, 0.11f, 1.0f, 1.0f, win_w, win_h);

    if (!filter_query.empty()) {
        draw_ui_text(filter_query, search_x + 8.0f, search_y + 7.0f, 11.5f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, win_w, win_h);
    } else {
        draw_ui_text("Filter channels...", search_x + 8.0f, search_y + 7.0f, 11.5f, 0.45f, 0.52f, 0.62f, 0.85f, 1.0f, win_w, win_h);
    }

    // Channel list container
    float list_y = search_y + search_h + 8.0f;
    float list_h = panel_h - (list_y - panel_y) - 8.0f;
    float item_h = 36.0f;

    float total_content_h = static_cast<float>(filtered_indices.size()) * item_h;
    float max_scroll = std::max(0.0f, total_content_h - list_h);
    float clamped_scroll = std::max(0.0f, std::min(max_scroll, scroll_y));

    // Virtualized rendering
    int first_visible = static_cast<int>(clamped_scroll / item_h);
    int visible_count = static_cast<int>(list_h / item_h) + 2;
    int last_visible = std::min(static_cast<int>(filtered_indices.size()), first_visible + visible_count);

    float item_w = panel_w - 24.0f - (max_scroll > 0.0f ? 8.0f : 0.0f);

    for (int idx = first_visible; idx < last_visible; idx++) {
        size_t orig_idx = filtered_indices[idx];
        const auto& chan = channels[orig_idx];

        float item_y = list_y + static_cast<float>(idx) * item_h - clamped_scroll;
        if (item_y + item_h < list_y || item_y > list_y + list_h) continue;

        bool is_active = (static_cast<int>(orig_idx) == active_channel_idx);
        bool item_hover = (mouse_x >= search_x && mouse_x <= search_x + item_w &&
                           mouse_y >= item_y && mouse_y <= item_y + item_h);

        if (is_active) {
            draw_ui_rounded_rect(search_x, item_y, item_w, item_h, 5.0f, 0.0f, 0.45f, 0.85f, 0.35f, 1.0f, win_w, win_h);
            draw_ui_rect(search_x, item_y + 4.0f, 3.0f, item_h - 8.0f, 0.0f, 0.85f, 1.0f, 1.0f, 1.0f, win_w, win_h);
        } else if (item_hover) {
            draw_ui_rounded_rect(search_x, item_y, item_w, item_h, 5.0f, 0.16f, 0.22f, 0.32f, 0.75f, 1.0f, win_w, win_h);
        }

        // Channel number
        std::string num_str = std::to_string(orig_idx + 1);
        draw_ui_text(num_str, search_x + 8.0f, item_y + 11.0f, 10.5f, 0.45f, 0.52f, 0.62f, 0.85f, 1.0f, win_w, win_h);

        float text_start_x = search_x + 36.0f;
        if (is_active) {
            draw_ui_circle(text_start_x + 2.0f, item_y + 18.0f, 2.5f, 0.0f, 0.85f, 1.0f, 1.0f, 1.0f, win_w, win_h);
            text_start_x += 10.0f;
        }

        // Channel name (truncated if too long)
        float max_title_w = item_w - (text_start_x - search_x) - 10.0f;
        std::string disp_title = chan.name;
        while (get_text_width(disp_title, 11.5f) > max_title_w && disp_title.size() > 4) {
            disp_title.pop_back();
        }
        if (disp_title.size() < chan.name.size()) disp_title += "...";

        float cr = is_active ? 0.0f : (item_hover ? 1.0f : 0.88f);
        float cg = is_active ? 0.88f : (item_hover ? 1.0f : 0.92f);
        float cb = is_active ? 1.0f : (item_hover ? 1.0f : 0.96f);
        draw_ui_text(disp_title, text_start_x, item_y + 11.0f, 11.5f, cr, cg, cb, 1.0f, 1.0f, win_w, win_h);
    }

    // Scrollbar if content exceeds height
    if (max_scroll > 0.0f) {
        float sbar_x = panel_x + panel_w - 9.0f;
        float sbar_w = 4.0f;
        draw_ui_rounded_rect(sbar_x, list_y, sbar_w, list_h, 2.0f, 0.15f, 0.18f, 0.25f, 0.5f, 1.0f, win_w, win_h);

        float thumb_h = std::max(20.0f, (list_h / total_content_h) * list_h);
        float thumb_y = list_y + (clamped_scroll / max_scroll) * (list_h - thumb_h);
        draw_ui_rounded_rect(sbar_x, thumb_y, sbar_w, thumb_h, 2.0f, 0.0f, 0.75f, 1.0f, 0.8f, 1.0f, win_w, win_h);
    }
}

int ShaderRenderer::hit_test_playlist_panel(int win_w, int win_h, double mouse_x, double mouse_y,
                                            const std::vector<PlaylistChannel>& channels, float scroll_y,
                                            bool is_fullscreen, const std::string& filter_query) {
    if (win_w <= 0 || win_h <= 0 || channels.empty()) return -1;

    float panel_w = std::min(360.0f, static_cast<float>(win_w) * 0.42f);
    float panel_y = is_fullscreen ? 14.0f : (kMenuBarHeight + 6.0f);
    float panel_h = static_cast<float>(win_h) - panel_y - 52.0f;
    float panel_x = static_cast<float>(win_w) - panel_w - 12.0f;

    if (mouse_x < panel_x || mouse_x > panel_x + panel_w || mouse_y < panel_y || mouse_y > panel_y + panel_h) {
        return -1;
    }

    // Close button [X]
    float close_sz = 22.0f;
    float close_x = panel_x + panel_w - close_sz - 10.0f;
    float close_y = panel_y + 9.0f;
    if (mouse_x >= close_x && mouse_x <= close_x + close_sz && mouse_y >= close_y && mouse_y <= close_y + close_sz) {
        return 1; // Close
    }

    // Search Bar
    float hdr_h = 40.0f;
    float search_y = panel_y + hdr_h + 8.0f;
    float search_h = 28.0f;
    float search_x = panel_x + 12.0f;
    float search_w = panel_w - 24.0f;
    if (mouse_x >= search_x && mouse_x <= search_x + search_w && mouse_y >= search_y && mouse_y <= search_y + search_h) {
        return 2; // Focus search
    }

    // Filter channels
    std::vector<size_t> filtered_indices;
    std::string query_lower = filter_query;
    for (char& c : query_lower) c = std::tolower(c);
    for (size_t i = 0; i < channels.size(); i++) {
        if (query_lower.empty()) {
            filtered_indices.push_back(i);
        } else {
            std::string name_lower = channels[i].name;
            for (char& c : name_lower) c = std::tolower(c);
            std::string group_lower = channels[i].group;
            for (char& c : group_lower) c = std::tolower(c);
            if (name_lower.find(query_lower) != std::string::npos || group_lower.find(query_lower) != std::string::npos) {
                filtered_indices.push_back(i);
            }
        }
    }

    float list_y = search_y + search_h + 8.0f;
    float list_h = panel_h - (list_y - panel_y) - 8.0f;
    float item_h = 36.0f;
    float total_content_h = static_cast<float>(filtered_indices.size()) * item_h;
    float max_scroll = std::max(0.0f, total_content_h - list_h);
    float clamped_scroll = std::max(0.0f, std::min(max_scroll, scroll_y));

    if (mouse_y >= list_y && mouse_y <= list_y + list_h) {
        float relative_y = static_cast<float>(mouse_y) - list_y + clamped_scroll;
        int clicked_idx = static_cast<int>(relative_y / item_h);
        if (clicked_idx >= 0 && clicked_idx < static_cast<int>(filtered_indices.size())) {
            return 100 + static_cast<int>(filtered_indices[clicked_idx]);
        }
    }

    return 0; // Clicked inside panel body
}


