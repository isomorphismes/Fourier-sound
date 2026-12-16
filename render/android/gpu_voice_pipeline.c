#include "gpu_voice_pipeline.h"
#include "voice_controls.h"
#include "voice_display.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>
#include <android/log.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#ifndef EGL_OPENGL_ES3_BIT_KHR
#define EGL_OPENGL_ES3_BIT_KHR 0x0040
#endif

#define GPU_LOG(...) \
    __android_log_print(ANDROID_LOG_INFO, "FourierVoiceGPU", __VA_ARGS__)
#define LOCAL_SIZE 64U

struct gpu_voice_pipeline {
    EGLDisplay display;
    EGLContext context;
    EGLSurface surface;
    GLuint sample_buffer;
    GLuint spectrum[2];
    GLuint init_program;
    GLuint stage_program, display_program;
    GLint render_stable;
    bool stabilize, redraw, history;
    GLuint display_buffer;
    GLint previous;
    GLuint render_program;
    GLint init_count;
    GLint init_bits;
    GLint stage_length;
    GLint stage_scale;
    GLint render_terms, render_cutoff;
    float cutoff;
    GLint render_radius;
    GLint render_center;
    GLint render_size;
    GLint render_peak_width, render_controls;
    uint32_t controls[48];
    bool held;
    float zoom;
    float radius_x, radius_y;
    float center_real, center_imaginary;
    size_t sample_count;
    size_t term_count;
    unsigned int fft_bits;
    int width;
    int height;
};

static const char *init_compute_source =
    "#version 310 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "layout(local_size_x = 64) in;\n"
    "layout(std430, binding = 0) readonly buffer InputSamples {\n"
    "    float samples[];\n"
    "};\n"
    "layout(std430, binding = 1) writeonly buffer OutputSpectrum {\n"
    "    vec2 spectrum[];\n"
    "};\n"
    "uniform uint uCount;\n"
    "uniform uint uBits;\n"
    "void main() {\n"
    "    uint index = gl_GlobalInvocationID.x;\n"
    "    if (index >= uCount) return;\n"
    "    uint destination = bitfieldReverse(index) >> (32u - uBits);\n"
    "    spectrum[destination] = vec2(samples[index], 0.0);\n"
    "}\n";

static const char *stage_compute_source =
    "#version 310 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "layout(local_size_x = 64) in;\n"
    "layout(std430, binding = 0) readonly buffer InputSpectrum {\n"
    "    vec2 inputSpectrum[];\n"
    "};\n"
    "layout(std430, binding = 1) writeonly buffer OutputSpectrum {\n"
    "    vec2 outputSpectrum[];\n"
    "};\n"
    "uniform uint uLength;\n"
    "uniform float uScale;\n"
    "const float TAU = 6.28318530717958647692;\n"
    "vec2 complexMultiply(vec2 a, vec2 b) {\n"
    "    return vec2(a.x * b.x - a.y * b.y,\n"
    "                a.x * b.y + a.y * b.x);\n"
    "}\n"
    "void main() {\n"
    "    uint pair = gl_GlobalInvocationID.x;\n"
    "    uint halfLength = uLength >> 1u;\n"
    "    uint pairCount = uint(inputSpectrum.length()) >> 1u;\n"
    "    if (pair >= pairCount) return;\n"
    "    uint block = (pair / halfLength) * uLength;\n"
    "    uint offset = pair % halfLength;\n"
    "    uint evenIndex = block + offset;\n"
    "    uint oddIndex = evenIndex + halfLength;\n"
    "    float angle = -TAU * float(offset) / float(uLength);\n"
    "    vec2 twiddle = vec2(cos(angle), sin(angle));\n"
    "    vec2 evenValue = inputSpectrum[evenIndex];\n"
    "    vec2 oddValue = complexMultiply(inputSpectrum[oddIndex], twiddle);\n"
    "    outputSpectrum[evenIndex] = (evenValue + oddValue) * uScale;\n"
    "    outputSpectrum[oddIndex] = (evenValue - oddValue) * uScale;\n"
    "}\n";

static const char *vertex_source =
    "#version 310 es\n"
    "precision highp float;\n"
    "out vec2 vUv;\n"
    "void main() {\n"
    "    vec2 position;\n"
    "    if (gl_VertexID == 0) position = vec2(-1.0, -1.0);\n"
    "    else if (gl_VertexID == 1) position = vec2(3.0, -1.0);\n"
    "    else position = vec2(-1.0, 3.0);\n"
    "    vUv = 0.5 * (position + vec2(1.0));\n"
    "    gl_Position = vec4(position, 0.0, 1.0);\n"
    "}\n";

static const char *fragment_source =
    "#version 310 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "layout(std430, binding = 0) readonly buffer Spectrum {\n"
    "vec2 coefficients[];\n"
    "};\n"
    "uniform bool uStable;\n"
    "uniform float uCutoff;\n"
    "uniform uint uTermCount;\n"
    "uniform vec2 uRadius;\n"
    "uniform vec2 uCenter;\n"
    "uniform vec2 uSize;\n"
    "uniform highp uvec3 uControls[16];\n"
    "uniform int uPeakWidth;\n"
    "layout(location = 0) out vec4 fragmentColor;\n"
    "const float TAU = 6.28318530717958647692;\n"
    "const float LOG10 = 2.30258509299404568402;\n"
    "vec2 complexMultiply(vec2 a, vec2 b) {\n"
    "return vec2(a.x * b.x - a.y * b.y,\n"
    "   a.x * b.y + a.y * b.x);\n"
    "}\n"
    "vec2 plotCoefficient(uint k) {\n"
    "if (k == 0u) return vec2(0.0);\n"
    "vec2 coefficient = coefficients[k];\n"
    "if (uCutoff < 0.0) return coefficient;\n"
    "float amplitude = length(coefficient);\n"
    "return vec2(amplitude >= uCutoff ? amplitude : 0.0, 0.0);\n"
    "}\n"
    "vec2 polynomial(vec2 z) {\n"
    "vec2 value = vec2(0.0);\n"
    "for (uint remaining = uTermCount; remaining > 0u; --remaining) {\n"
    " uint k = remaining - 1u;\n"
    " vec2 coefficient = plotCoefficient(k);\n"
    " value = complexMultiply(value, z) + coefficient;\n"
    "}\n"
    "return value;\n"
    "}\n"
    "float srgbComponent(float linearValue) {\n"
    "float value = max(linearValue, 0.0);\n"
    "if (value <= 0.0031308) return 12.92 * value;\n"
    "return 1.055 * pow(value, 1.0 / 2.4) - 0.055;\n"
    "}\n"
    "vec3 hclToSrgb(float hueDegrees, float chroma, float lightness) {\n"
    "const float whiteUPrime = 0.19783982482140777;\n"
    "const float whiteVPrime = 0.46833630293240974;\n"
    "float hue = radians(hueDegrees);\n"
    "float uStar = chroma * cos(hue);\n"
    "float vStar = chroma * sin(hue);\n"
    "float y = lightness > 8.0\n"
    " ? pow((lightness + 16.0) / 116.0, 3.0)\n"
    " : lightness / 903.2962962962963;\n"
    "float uPrime = uStar / (13.0 * lightness) + whiteUPrime;\n"
    "float vPrime = vStar / (13.0 * lightness) + whiteVPrime;\n"
    "float x = (9.0 * y * uPrime) / (4.0 * vPrime);\n"
    "float z = y * (12.0 - 3.0 * uPrime - 20.0 * vPrime) /\n"
    "  (4.0 * vPrime);\n"
    "vec3 linearRgb = vec3(\n"
    " 3.2404542 * x - 1.5371385 * y - 0.4985314 * z,\n"
    " -0.9692660 * x + 1.8760108 * y + 0.0415560 * z,\n"
    " 0.0556434 * x - 0.2040259 * y + 1.0572252 * z);\n"
    "return clamp(vec3(srgbComponent(linearRgb.r),\n"
    "    srgbComponent(linearRgb.g),\n"
    "    srgbComponent(linearRgb.b)), 0.0, 1.0);\n"
    "}\n"
    "vec3 wegertColor(vec2 value) {\n"
    "float phase = all(equal(value, vec2(0.0))) ? 0.0 : atan(value.y, value.x);\n"
    /* Squaring a component of z^23 can overflow even though both
     * components are finite. Scale before the Euclidean norm. */
    "float scale = max(1.0, max(abs(value.x), abs(value.y)));\n"
    "float magnitude = max(length(value / scale), 1.0e-12) * scale;\n"
    "float hueDegrees = 360.0 * fract(phase / TAU);\n"
    "float modulusBand = fract(log(magnitude) / LOG10);\n"
    "float lightness = 66.0 + 4.0 * modulusBand\n"
    " + 3.0 * fract(hueDegrees / 100.0);\n"
    "return hclToSrgb(hueDegrees, 45.0, lightness);\n"
    "}\n"
    /* A bin-centred cosine of amplitude A contributes A/4 to its positive
     * bin after periodic Hann and normalized FFT. Each doubling adds a row. */
    "vec3 liveMeter(int x, int y) {\n"
    "int column = x - 2;\n"
    "if (column >= 0 && column < 92) {\n"
    " if (y == 5 || y == 6)\n"
    "  return column < uPeakWidth ? vec3(232,203,139) : (uCutoff < 0.0 ? vec3(69) : vec3(42,76,115));\n"
    " if (y >= 8 && y <= 19 && column % 4 < 3) {\n"
    "  int bin = 1 + column / 4;\n"
    "  float level = max(4.0 * length(coefficients[uStable?bin+24:bin]), 1.0 / 4096.0);\n"
    "  float height = clamp(floor(12.5 + log2(level)), 0.0, 12.0);\n"
    "  if (float(y - 8) < height) return uCutoff < 0.0 ? vec3(168,213,186) : vec3(114,186,255);\n"
    " }\n"
    "}\n"
    "return vec3(33);\n"
    "}\n"
    "void main() {\n"
    "ivec2 p = ivec2(floor(gl_FragCoord.xy));\n"
    "if (uPeakWidth >= 0 && p.x >= 1 && p.x <= 94 && p.y >= 4 && p.y <= 21) {\n"
    " fragmentColor = vec4(liveMeter(p.x, p.y) / 255.0, 1.0);\n"
    " return;\n"
    "}\n"
    "int x = p.x, y = 177 - p.y;\n"
    "if (uPeakWidth >= 0 && y >= 0 && y < 16) {\n"
    " uint word = uControls[y][x / 32];\n"
    " bool ink = (word & (1u << uint(x % 32))) != 0u;\n"
    " bool stepButton = (x >= 16 && x < 32) || (x >= 64 && x < 80);\n"
    " float gray = ink ? 244.0 : (stepButton ? 56.0 : 33.0);\n"
    " fragmentColor = vec4(vec3(gray / 255.0), 1.0);\n"
    " return;\n"
    "}\n"
    "vec2 unit = (gl_FragCoord.xy - vec2(0.5)) / (uSize - vec2(1.0));\n"
    "vec2 z = vec2(mix(-uRadius.x, uRadius.x, unit.x),\n"
    "   mix(-uRadius.y, uRadius.y, unit.y));\n"
    "z += uCenter;\n"
    "vec3 color = wegertColor(polynomial(z));\n"
    "if (uStable) {\n"
    "   float r = length(z);\n"
    "   float ring = abs(r - 0.125 * floor(8.0*r + 0.5));\n"
    "   float guide = ring < min(0.02,uRadius.x/48.0) ? 61.0 : 33.0;\n"
    "   color = mix(vec3(guide/255.0),color,coefficients[0].x);\n"
    "}\n"
    "fragmentColor = vec4(color, 1.0);\n"
    "}\n";

static bool power_of_two(size_t value)
{
    return value >= 2U && (value & (value - 1U)) == 0U;
}

static unsigned int bit_count(size_t value)
{
    unsigned int bits = 0U;
    while (value > 1U) {
        value >>= 1U;
        ++bits;
    }
    return bits;
}

static bool gl_ok(const char *where)
{
    bool ok = true;
    GLenum error;
    while ((error = glGetError()) != GL_NO_ERROR) {
        GPU_LOG("GPU_GL_ERROR where=%s code=0x%x", where, (unsigned)error);
        ok = false;
    }
    return ok;
}

static GLuint compile_shader(GLenum type, const char *source)
{
    GLuint shader = glCreateShader(type);
    if (!shader) return 0U;

    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);

    GLint compiled = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (compiled == GL_TRUE) return shader;

    char log[2048];
    GLsizei length = 0;
    glGetShaderInfoLog(shader, (GLsizei)sizeof(log), &length, log);
    GPU_LOG("GPU_SHADER_COMPILE_FAIL type=0x%x log=%.*s",
            (unsigned)type, (int)length, log);
    glDeleteShader(shader);
    return 0U;
}

static GLuint link_program(GLuint first, GLuint second)
{
    GLuint program = glCreateProgram();
    if (!program) return 0U;

    glAttachShader(program, first);
    if (second) glAttachShader(program, second);
    glLinkProgram(program);

    GLint linked = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (linked == GL_TRUE) return program;

    char log[2048];
    GLsizei length = 0;
    glGetProgramInfoLog(program, (GLsizei)sizeof(log), &length, log);
    GPU_LOG("GPU_PROGRAM_LINK_FAIL log=%.*s", (int)length, log);
    glDeleteProgram(program);
    return 0U;
}

static GLuint build_compute_program(const char *source)
{
    GLuint compute = compile_shader(GL_COMPUTE_SHADER, source);
    if (!compute) return 0U;
    GLuint program = link_program(compute, 0U);
    glDeleteShader(compute);
    return program;
}

static GLuint build_render_program(void)
{
    GLuint vertex = compile_shader(GL_VERTEX_SHADER, vertex_source);
    if (!vertex) return 0U;
    GLuint fragment = compile_shader(GL_FRAGMENT_SHADER, fragment_source);
    if (!fragment) {
        glDeleteShader(vertex);
        return 0U;
    }

    GLuint program = link_program(vertex, fragment);
    glDeleteShader(vertex);
    glDeleteShader(fragment);
    return program;
}

static bool locate_uniforms(struct gpu_voice_pipeline *pipeline)
{
    pipeline->init_count =
        glGetUniformLocation(pipeline->init_program, "uCount");
    pipeline->init_bits =
        glGetUniformLocation(pipeline->init_program, "uBits");
    pipeline->stage_length =
        glGetUniformLocation(pipeline->stage_program, "uLength");
    pipeline->stage_scale =
        glGetUniformLocation(pipeline->stage_program, "uScale");
    pipeline->previous = glGetUniformLocation(pipeline->display_program, "previous");
    pipeline->render_stable = glGetUniformLocation(pipeline->render_program, "uStable");
    pipeline->render_cutoff = glGetUniformLocation(pipeline->render_program, "uCutoff");
    pipeline->render_terms =
        glGetUniformLocation(pipeline->render_program, "uTermCount");
    pipeline->render_radius =
        glGetUniformLocation(pipeline->render_program, "uRadius");
    pipeline->render_center =
        glGetUniformLocation(pipeline->render_program, "uCenter");
    pipeline->render_size =
        glGetUniformLocation(pipeline->render_program, "uSize");
    pipeline->render_controls = glGetUniformLocation(pipeline->render_program, "uControls[0]");
    pipeline->render_peak_width =
        glGetUniformLocation(pipeline->render_program, "uPeakWidth");

    return pipeline->previous >= 0 && pipeline->render_stable >= 0 && pipeline->init_count >= 0 &&
           pipeline->init_bits >= 0 &&
           pipeline->stage_length >= 0 &&
           pipeline->stage_scale >= 0 &&
           pipeline->render_cutoff >= 0 && pipeline->render_terms >= 0 &&
           pipeline->render_radius >= 0 && pipeline->render_center >= 0 &&
           pipeline->render_size >= 0 &&
           pipeline->render_peak_width >= 0 && pipeline->render_controls >= 0;
}

static bool initialize_egl(struct gpu_voice_pipeline *pipeline,
                           ANativeWindow *window,
                           int requested_width,
                           int requested_height)
{
#ifdef FOURIER_GPU_DIAGNOSTICS
    pipeline->display = window ? eglGetDisplay(EGL_DEFAULT_DISPLAY) :
        eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, NULL, NULL);
#else
    pipeline->display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
#endif
    if (pipeline->display == EGL_NO_DISPLAY) return false;

    EGLint major = 0;
    EGLint minor = 0;
    if (eglInitialize(pipeline->display, &major, &minor) != EGL_TRUE)
        return false;
    if (eglBindAPI(EGL_OPENGL_ES_API) != EGL_TRUE) return false;

    const EGLint config_attributes[] = {
        EGL_SURFACE_TYPE, window ? EGL_WINDOW_BIT : EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_NONE
    };
    EGLConfig config = NULL;
    EGLint config_count = 0;
    if (eglChooseConfig(pipeline->display, config_attributes,
                        &config, 1, &config_count) != EGL_TRUE ||
        config_count < 1)
        return false;

    EGLint format = 0;
    if (eglGetConfigAttrib(
            pipeline->display, config, EGL_NATIVE_VISUAL_ID, &format) != EGL_TRUE)
        return false;
    if (window && ANativeWindow_setBuffersGeometry(
            window, requested_width, requested_height, format) != 0)
        return false;

    const EGLint context_attributes[] = {
        EGL_CONTEXT_CLIENT_VERSION, 3,
        EGL_NONE
    };
    pipeline->context = eglCreateContext(
        pipeline->display, config, EGL_NO_CONTEXT, context_attributes);
    if (pipeline->context == EGL_NO_CONTEXT) return false;

#ifdef FOURIER_GPU_DIAGNOSTICS
    const EGLint pbuffer_attributes[] = {
        EGL_WIDTH, requested_width, EGL_HEIGHT, requested_height, EGL_NONE};
    pipeline->surface = window ?
        eglCreateWindowSurface(pipeline->display, config, window, NULL) :
        eglCreatePbufferSurface(pipeline->display, config, pbuffer_attributes);
#else
    pipeline->surface = eglCreateWindowSurface(pipeline->display, config, window, NULL);
#endif
    if (pipeline->surface == EGL_NO_SURFACE) return false;

    if (eglMakeCurrent(pipeline->display, pipeline->surface,
                       pipeline->surface, pipeline->context) != EGL_TRUE)
        return false;

    EGLint width = 0;
    EGLint height = 0;
    if (eglQuerySurface(
            pipeline->display, pipeline->surface, EGL_WIDTH, &width) != EGL_TRUE ||
        eglQuerySurface(
            pipeline->display, pipeline->surface, EGL_HEIGHT, &height) != EGL_TRUE)
        return false;
    pipeline->width = width;
    pipeline->height = height;

    GLint gl_major = 0;
    GLint gl_minor = 0;
    glGetIntegerv(GL_MAJOR_VERSION, &gl_major);
    glGetIntegerv(GL_MINOR_VERSION, &gl_minor);
    if (gl_major < 3 || (gl_major == 3 && gl_minor < 1)) {
        GPU_LOG("GPU_GL_VERSION_UNSUPPORTED major=%d minor=%d", gl_major, gl_minor);
        return false;
    }

    GLint max_invocations = 0;
    GLint max_bindings = 0;
    glGetIntegerv(GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS, &max_invocations);
    glGetIntegerv(GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS, &max_bindings);
    GPU_LOG("GPU_READY egl=%d.%d gl=%d.%d renderer=%s surface=%dx%d "
            "max_compute_invocations=%d ssbo_bindings=%d",
            major, minor, gl_major, gl_minor,
            (const char *)glGetString(GL_RENDERER),
            pipeline->width, pipeline->height,
            max_invocations, max_bindings);
    return gl_ok("egl-init");
}

static bool initialize_gl(struct gpu_voice_pipeline *pipeline)
{
    pipeline->init_program = build_compute_program(init_compute_source);
    pipeline->stage_program = build_compute_program(stage_compute_source);
    pipeline->display_program = build_compute_program(display_source);
    if (!pipeline->display_program) return false;
    pipeline->render_program = build_render_program();
    if (!pipeline->init_program ||
        !pipeline->stage_program ||
        !pipeline->render_program)
        return false;

    if (!locate_uniforms(pipeline)) {
        GPU_LOG("GPU_UNIFORM_LOOKUP_FAIL");
        return false;
    }

    glGenBuffers(1, &pipeline->sample_buffer);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, pipeline->sample_buffer);
    glBufferData(
        GL_SHADER_STORAGE_BUFFER,
        (GLsizeiptr)(pipeline->sample_count * sizeof(float)),
        NULL, GL_DYNAMIC_DRAW);

    glGenBuffers(1, &pipeline->display_buffer);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, pipeline->display_buffer);
    glBufferData(GL_SHADER_STORAGE_BUFFER, 48 * 2 * sizeof(float), NULL, GL_DYNAMIC_DRAW);
    glGenBuffers(2, pipeline->spectrum);
    for (size_t index = 0U; index < 2U; ++index) {
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, pipeline->spectrum[index]);
        glBufferData(
            GL_SHADER_STORAGE_BUFFER,
            (GLsizeiptr)(pipeline->sample_count * 2U * sizeof(float)),
            NULL, GL_DYNAMIC_DRAW);
    }
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0U);

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glViewport(0, 0, pipeline->width, pipeline->height);
    return gl_ok("gl-init");
}

struct gpu_voice_pipeline *gpu_voice_pipeline_create(
    ANativeWindow *window,
    size_t sample_count,
    size_t term_count,
    int requested_width,
    int requested_height)
{
    if (
#ifndef FOURIER_GPU_DIAGNOSTICS
        !window ||
#endif
        !power_of_two(sample_count) || sample_count > 1048576U ||
        term_count == 0U || term_count > sample_count ||
        requested_width < 2 || requested_height < 2)
        return NULL;

    struct gpu_voice_pipeline *pipeline =
        calloc(1U, sizeof(*pipeline));
    if (!pipeline) return NULL;

    pipeline->display = EGL_NO_DISPLAY;
    pipeline->context = EGL_NO_CONTEXT;
    pipeline->surface = EGL_NO_SURFACE;
    pipeline->sample_count = sample_count;
    pipeline->term_count = term_count;
    pipeline->fft_bits = bit_count(sample_count);
    gpu_voice_pipeline_view(pipeline, 1.0f, 0.0f, 0.0f, false, -1.0f);

    if (!initialize_egl(
            pipeline, window, requested_width, requested_height) ||
        !initialize_gl(pipeline)) {
        GPU_LOG("GPU_CREATE_FAIL egl_error=0x%x", (unsigned)eglGetError());
        gpu_voice_pipeline_destroy(&pipeline);
        return NULL;
    }

    GPU_LOG("GPU_PIPELINE sample_count=%zu fft_stages=%u terms=%zu "
            "spectrum_readback=none",
            pipeline->sample_count, pipeline->fft_bits, pipeline->term_count);
    return pipeline;
}

void gpu_voice_pipeline_destroy(struct gpu_voice_pipeline **pipeline_pointer)
{
    if (!pipeline_pointer || !*pipeline_pointer) return;
    struct gpu_voice_pipeline *pipeline = *pipeline_pointer;

    if (pipeline->display != EGL_NO_DISPLAY &&
        pipeline->context != EGL_NO_CONTEXT &&
        pipeline->surface != EGL_NO_SURFACE)
        (void)eglMakeCurrent(pipeline->display, pipeline->surface,
                             pipeline->surface, pipeline->context);

    if (pipeline->display_buffer) glDeleteBuffers(1, &pipeline->display_buffer);
    if (pipeline->sample_buffer) glDeleteBuffers(1, &pipeline->sample_buffer);
    if (pipeline->spectrum[0] || pipeline->spectrum[1])
        glDeleteBuffers(2, pipeline->spectrum);
    if (pipeline->init_program) glDeleteProgram(pipeline->init_program);
    if (pipeline->display_program) glDeleteProgram(pipeline->display_program);
    if (pipeline->stage_program) glDeleteProgram(pipeline->stage_program);
    if (pipeline->render_program) glDeleteProgram(pipeline->render_program);

    if (pipeline->display != EGL_NO_DISPLAY) {
        (void)eglMakeCurrent(
            pipeline->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (pipeline->surface != EGL_NO_SURFACE)
            (void)eglDestroySurface(pipeline->display, pipeline->surface);
        if (pipeline->context != EGL_NO_CONTEXT)
            (void)eglDestroyContext(pipeline->display, pipeline->context);
        (void)eglTerminate(pipeline->display);
    }

    free(pipeline);
    *pipeline_pointer = NULL;
}

static enum gpu_voice_result run_fft(
    struct gpu_voice_pipeline *pipeline,
    const float *samples)
{
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, pipeline->sample_buffer);
    glBufferSubData(
        GL_SHADER_STORAGE_BUFFER, 0,
        (GLsizeiptr)(pipeline->sample_count * sizeof(float)),
        samples);

    glUseProgram(pipeline->init_program);
    glBindBufferBase(
        GL_SHADER_STORAGE_BUFFER, 0U, pipeline->sample_buffer);
    glBindBufferBase(
        GL_SHADER_STORAGE_BUFFER, 1U, pipeline->spectrum[0]);
    glUniform1ui(pipeline->init_count, (GLuint)pipeline->sample_count);
    glUniform1ui(pipeline->init_bits, pipeline->fft_bits);
    GLuint init_groups =
        (GLuint)((pipeline->sample_count + LOCAL_SIZE - 1U) ÷ LOCAL_SIZE);
    glDispatchCompute(init_groups, 1U, 1U);
    glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

    GLuint source = pipeline->spectrum[0];
    GLuint destination = pipeline->spectrum[1];
    for (size_t length = 2U; length <= pipeline->sample_count; length <<= 1U) {
        glUseProgram(pipeline->stage_program);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0U, source);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1U, destination);
        glUniform1ui(pipeline->stage_length, (GLuint)length);
        glUniform1f(
            pipeline->stage_scale,
            length == pipeline->sample_count
                ? 1.0f ÷ (float)pipeline->sample_count
                : 1.0f);

        size_t pair_count = pipeline->sample_count ÷ 2U;
        GLuint groups =
            (GLuint)((pair_count + LOCAL_SIZE - 1U) ÷ LOCAL_SIZE);
        glDispatchCompute(groups, 1U, 1U);
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

        GLuint swap = source;
        source = destination;
        destination = swap;
    }

    pipeline->spectrum[0] = source;
    pipeline->spectrum[1] = destination;
    return gl_ok("fft") ? GPU_VOICE_OK : GPU_VOICE_GL_ERROR;
}

void gpu_voice_pipeline_view(struct gpu_voice_pipeline *pipeline,
    float zoom, float center_real, float center_imaginary, bool held, float cutoff)
{
    if (!pipeline || !(zoom >= 0.03125f && zoom <= 32.0f)) return;
    if (pipeline->zoom != zoom || pipeline->held != held) {
        voice_control_bits(zoom, held, pipeline->controls);
        pipeline->zoom = zoom;
        pipeline->held = held;
    }
    pipeline->radius_x ← 0.44f ÷ zoom;
    pipeline->radius_y ← 0.88f ÷ zoom;
    pipeline->cutoff = cutoff;
    pipeline->center_real ← center_real;
    pipeline->center_imaginary ← center_imaginary;
}

void gpu_voice_pipeline_stabilize(struct gpu_voice_pipeline *pipeline, bool enabled,
                                  bool redraw, bool reset)
{
    pipeline->stabilize = enabled;
    pipeline->redraw = redraw;
    if (reset) pipeline->history = false;
}

static void prepare_voice_display(struct gpu_voice_pipeline *pipeline)
{
    if (pipeline->redraw && pipeline->history) return;
    glUseProgram(pipeline->display_program);
    glUniform1i(pipeline->previous, pipeline->history ? 1 : 0);
    pipeline->history = true;
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0U, pipeline->spectrum[0]);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1U, pipeline->display_buffer);
    glDispatchCompute(1U, 1U, 1U);
    glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
}

static enum gpu_voice_result render(
    struct gpu_voice_pipeline *pipeline,
    const float *samples,
    size_t sample_count,
    GLint peak_width)
{
    if (!pipeline || !samples || sample_count != pipeline->sample_count)
        return GPU_VOICE_INVALID;

    enum gpu_voice_result result = run_fft(pipeline, samples);
    if (result != GPU_VOICE_OK) return result;

    bool stable = pipeline->stabilize && pipeline->cutoff < 0 && peak_width >= 0 && sample_count == 1024U;
    if (peak_width >= 0 && sample_count == 1024U && (stable || pipeline->redraw))
        prepare_voice_display(pipeline);
    glUseProgram(pipeline->render_program);
    glUniform1i(pipeline->render_stable, stable ? 1 : 0);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0U, stable ? pipeline->display_buffer : pipeline->spectrum[0]);
    glUniform1f(pipeline->render_cutoff, peak_width < 0 ? -1.0f : pipeline->cutoff);
    glUniform1ui(pipeline->render_terms, (GLuint)pipeline->term_count);
    glUniform2f(pipeline->render_radius, pipeline->radius_x, pipeline->radius_y);
    glUniform2f(pipeline->render_center, pipeline->center_real, pipeline->center_imaginary);
    glUniform2f(pipeline->render_size, (float)pipeline->width, (float)pipeline->height);
    if (peak_width >= 0) glUniform3uiv(pipeline->render_controls, 16, pipeline->controls);
    glUniform1i(pipeline->render_peak_width, peak_width);
    glViewport(0, 0, pipeline->width, pipeline->height);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    glMemoryBarrier(GL_FRAMEBUFFER_BARRIER_BIT);
    if (!gl_ok("render")) return GPU_VOICE_GL_ERROR;
    if (eglSwapBuffers(pipeline->display, pipeline->surface) != EGL_TRUE)
        return GPU_VOICE_SWAP_ERROR;
    return GPU_VOICE_OK;
}

enum gpu_voice_result gpu_voice_pipeline_render(
    struct gpu_voice_pipeline *pipeline,
    const float *samples,
    size_t sample_count)
{
    return render(pipeline, samples, sample_count, -1);
}

enum gpu_voice_result gpu_voice_pipeline_render_live(
    struct gpu_voice_pipeline *pipeline,
    const float *samples,
    size_t sample_count,
    unsigned int peak_width)
{
    if (!pipeline || peak_width > 92U) return GPU_VOICE_INVALID;
    if (pipeline->width != 96 || pipeline->height != 192 ||
        pipeline->term_count != 24U)
        return gpu_voice_pipeline_render(pipeline, samples, sample_count);
    return render(pipeline, samples, sample_count, (GLint)peak_width);
}

#ifdef FOURIER_GPU_DIAGNOSTICS
/* Deliberately absent from the shipping object. Only tests may read back. */
bool gpu_voice_pipeline_read_coefficients(struct gpu_voice_pipeline *pipeline,
                                         float *pairs, size_t capacity)
{
    if (!pipeline || !pairs || capacity < pipeline->sample_count * 2U) return false;
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, pipeline->spectrum[0]);
    size_t bytes = pipeline->sample_count * 2U * sizeof(float);
    const float *mapped = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0,
        (GLsizeiptr)bytes, GL_MAP_READ_BIT);
    if (!mapped) return false;
    for (size_t index = 0; index < pipeline->sample_count * 2U; ++index)
        pairs[index] = mapped[index];
    return glUnmapBuffer(GL_SHADER_STORAGE_BUFFER) == GL_TRUE && gl_ok("diagnostic-readback");
}
#endif

const char *gpu_voice_result_text(enum gpu_voice_result result)
{
    switch (result) {
    case GPU_VOICE_OK: return "ok";
    case GPU_VOICE_INVALID: return "invalid argument";
    case GPU_VOICE_EGL_ERROR: return "EGL error";
    case GPU_VOICE_GL_ERROR: return "OpenGL ES error";
    case GPU_VOICE_SWAP_ERROR: return "buffer swap error";
    }
    return "unknown GPU voice result";
}
