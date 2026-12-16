// Offline render of a Stage Mapper shader layer, with an optional filter on top, like ofApp::drawFilter.
// build: gcc -O2 -o render_shader render_shader.c -lGLEW -lglfw -lGL
// usage: render_shader gen.frag|- filter.frag|- amount W H fps t0 seconds bpm [part0 start end] > frames.rgb
// (rgb24, bottom-up). t0: song seconds; part0: where the part starts (song seconds, 0 by default), start
// and end: the beats of the part where the filter is on (the layer's start and end; elsewhere the picture
// goes through untouched), for partBeat and progress
// gen '-': the frames come from stdin (rgb24, bottom-up), the filter on them
#include <GL/glew.h>
#include <GLFW/glfw3.h>
#include <stdio.h>
#include <stdlib.h>

static char *slurp(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(1); }
    fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f);
    char *s = malloc(n + 1); fread(s, 1, n, f); s[n] = 0; fclose(f);
    return s;
}

static GLuint program(const char *fragPath)
{
    const char *vert = "#version 150\nin vec2 pos;\nvoid main(){gl_Position=vec4(pos,0.0,1.0);}\n";
    char *frag = slurp(fragPath);
    GLuint p = glCreateProgram();
    const char *srcs[2] = {vert, frag};
    GLenum types[2] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
    for (int i = 0; i < 2; i++) {
        GLuint s = glCreateShader(types[i]);
        glShaderSource(s, 1, &srcs[i], NULL); glCompileShader(s);
        GLint ok; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) { char log[4096]; glGetShaderInfoLog(s, 4096, NULL, log); fprintf(stderr, "%s:\n%s\n", i ? fragPath : "vert", log); exit(1); }
        glAttachShader(p, s);
    }
    glBindAttribLocation(p, 0, "pos");
    glLinkProgram(p);
    GLint ok; glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { char log[4096]; glGetProgramInfoLog(p, 4096, NULL, log); fprintf(stderr, "link %s:\n%s\n", fragPath, log); exit(1); }
    return p;
}

static GLuint target(int w, int h, GLuint *tex)
{
    glGenTextures(1, tex);
    glBindTexture(GL_TEXTURE_RECTANGLE, *tex);
    glTexImage2D(GL_TEXTURE_RECTANGLE, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_RECTANGLE, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_RECTANGLE, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_RECTANGLE, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_RECTANGLE, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    GLuint fbo; glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_RECTANGLE, *tex, 0);
    return fbo;
}

static void common(GLuint p, int w, int h, float t, float bpm)
{
    glUseProgram(p);
    glUniform2f(glGetUniformLocation(p, "resolution"), w, h);
    glUniform1f(glGetUniformLocation(p, "time"), t);
    glUniform1f(glGetUniformLocation(p, "beat"), t * bpm / 60.0f);
    glUniform1f(glGetUniformLocation(p, "bpm"), bpm);
    glUniform1i(glGetUniformLocation(p, "screenId"), 0);
    while (glGetError() != GL_NO_ERROR) {}  // screenId declared float in some shaders: left at 0, as in Stage Mapper
}

int main(int argc, char **argv)
{
    if (argc != 10 && argc != 13) { fprintf(stderr, "usage: %s gen.frag filter.frag|- amount W H fps t0 seconds bpm [part0 start end]\n", argv[0]); return 1; }
    float amount = atof(argv[3]); int w = atoi(argv[4]), h = atoi(argv[5]);
    float fps = atof(argv[6]), t0 = atof(argv[7]), seconds = atof(argv[8]), bpm = atof(argv[9]);
    int withFilter = argv[2][0] != '-';
    float part0 = argc == 13 ? atof(argv[10]) : 0.0f, start = argc == 13 ? atof(argv[11]) : 0.0f;
    float end = argc == 13 ? atof(argv[12]) : 1e9f;
    glfwInit();
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3); glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE); glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
    GLFWwindow *win = glfwCreateWindow(64, 64, "preview", NULL, NULL);
    if (!win) { fprintf(stderr, "no GL context\n"); return 1; }
    glfwMakeContextCurrent(win);
    glewExperimental = GL_TRUE; glewInit(); glGetError();

    int fromStdin = argv[1][0] == '-';
    GLuint gen = fromStdin ? 0 : program(argv[1]), filter = withFilter ? program(argv[2]) : 0;
    GLuint texA, texB, prevTex;
    GLuint fboA = target(w, h, &texA), fboB = target(w, h, &texB), fboPrev = target(w, h, &prevTex);
    float quad[] = {-1, -1, 1, -1, -1, 1, 1, 1};
    GLuint vao, vbo; glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glGenBuffers(1, &vbo); glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
    glViewport(0, 0, w, h);
    unsigned char *pixels = malloc((size_t)w * h * 3);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    int frames = (int)(seconds * fps + 0.5f);
    for (int i = 0; i < frames; i++) {
        float t = t0 + i / fps;
        if (fromStdin) {
            if (fread(pixels, 1, (size_t)w * h * 3, stdin) != (size_t)w * h * 3) break;
            glBindTexture(GL_TEXTURE_RECTANGLE, texA);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glTexSubImage2D(GL_TEXTURE_RECTANGLE, 0, 0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, pixels);
        } else {
            glBindFramebuffer(GL_FRAMEBUFFER, fboA);
            common(gen, w, h, t, bpm);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }
        GLuint out = fboA;
        float partBeat = (t - part0) * bpm / 60.0f;
        if (withFilter && partBeat >= start && partBeat < end) {
            glBindFramebuffer(GL_FRAMEBUFFER, fboB);
            common(filter, w, h, t, bpm);
            glUniform1f(glGetUniformLocation(filter, "amount"), amount);
            glUniform1f(glGetUniformLocation(filter, "partBeat"), partBeat);
            glUniform1f(glGetUniformLocation(filter, "progress"), end < 1e9f ? (partBeat - start) / (end - start) : 0.0f);
            glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_RECTANGLE, texA);
            glUniform1i(glGetUniformLocation(filter, "tex0"), 1);
            glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_RECTANGLE, prevTex);
            glUniform1i(glGetUniformLocation(filter, "previous"), 2);
            glGetError();
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            out = fboB;
        }
        if (withFilter) {  // previous: the picture shown, filtered or not
            glBindFramebuffer(GL_READ_FRAMEBUFFER, out); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fboPrev);
            glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        }
        glBindFramebuffer(GL_FRAMEBUFFER, out);
        glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, pixels);
        fwrite(pixels, 1, (size_t)w * h * 3, stdout);
    }
    return 0;
}
