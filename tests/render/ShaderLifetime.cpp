#include <glad/glad.h>
#include <GLFW/glfw3.h>

#include "TestFramework.h"
#include "sage/core/Log.h"
#include "sage/core/Window.h"
#include "sage/rhi/GraphicsDevice.h"

#include <array>
#include <stdexcept>

namespace {
sage::rhi::GraphicsDevice* Device = nullptr;
const std::string Vertex = R"(#version 330 core
uniform vec3 sharedValue;
out vec3 color;
void main() { color = vec3(1.0) + sharedValue; gl_Position = vec4(0.0, 0.0, 0.0, 1.0); }
)";
const std::string Fragment = R"(#version 330 core
in vec3 color;
out vec4 pixel;
void main() { pixel = vec4(color, 1.0); }
)";
const std::string MismatchedFragment = R"(#version 330 core
uniform vec4 sharedValue;
in vec3 color;
out vec4 pixel;
void main() { pixel = vec4(color, 1.0) + sharedValue; }
)";
const std::string Invalid = "#version 330 core\nvoid main() { invalid GLSL; }";

enum class CreationFailure { None, Vertex, Fragment, Program };

// Record real GL names without allocations in the interposed creation calls.
// Compilation, linking, deletion and glIs* queries run on the actual driver.
class Objects {
public:
    explicit Objects(CreationFailure failure = CreationFailure::None) : m_failure(failure) {
        s_current = this;
        glad_glCreateShader = CreateShader;
        glad_glCreateProgram = CreateProgram;
    }
    ~Objects() {
        glad_glCreateShader = m_createShader;
        glad_glCreateProgram = m_createProgram;
        s_current = nullptr;
    }
    Objects(const Objects&) = delete;
    Objects& operator=(const Objects&) = delete;

    std::array<GLuint, 2> Shaders{};
    GLuint Program = 0;
    int ShaderCalls = 0;
    int ProgramCalls = 0;

    void CheckShadersDeleted() const {
        for (GLuint shader : Shaders) if (shader) CHECK_FALSE(glIsShader(shader));
    }
    void CheckAllDeleted() const {
        CheckShadersDeleted();
        if (Program) CHECK_FALSE(glIsProgram(Program));
    }
private:
    static GLuint APIENTRY CreateShader(GLenum type) {
        auto& self = *s_current;
        const int index = self.ShaderCalls++;
        if ((self.m_failure == CreationFailure::Vertex && type == GL_VERTEX_SHADER) ||
            (self.m_failure == CreationFailure::Fragment && type == GL_FRAGMENT_SHADER)) return 0;
        const GLuint shader = self.m_createShader(type);
        if (index < int(self.Shaders.size())) self.Shaders[size_t(index)] = shader;
        return shader;
    }
    static GLuint APIENTRY CreateProgram() {
        auto& self = *s_current;
        ++self.ProgramCalls;
        if (self.m_failure == CreationFailure::Program) return 0;
        return self.Program = self.m_createProgram();
    }
    static inline Objects* s_current = nullptr;
    PFNGLCREATESHADERPROC m_createShader = glad_glCreateShader;
    PFNGLCREATEPROGRAMPROC m_createProgram = glad_glCreateProgram;
    CreationFailure m_failure;
};

void CheckFailure(const std::string& vertex, const std::string& fragment,
                  const char* diagnostic, int shaders, int programs,
                  CreationFailure failure = CreationFailure::None) {
    GLint previous = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &previous);
    Objects objects(failure);
    std::string error;
    try { auto program = Device->CreateShaderProgram(vertex, fragment); }
    catch (const std::runtime_error& e) { error = e.what(); }
    CHECK_TRUE(error.find(diagnostic) != std::string::npos);
    CHECK_EQ(objects.ShaderCalls, shaders);
    CHECK_EQ(objects.ProgramCalls, programs);
    objects.CheckAllDeleted();
    GLint current = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &current);
    CHECK_EQ(current, previous);
    CHECK_EQ(glGetError(), GLenum(GL_NO_ERROR));
}
}

TEST(opengl_shader_repeated_compile_failures_release_all_names) {
    for (int i = 0; i < 32; ++i) {
        CheckFailure(Invalid, Fragment, "VERTEX", 1, 0);
        CheckFailure(Vertex, Invalid, "FRAGMENT", 2, 0);
    }
}

TEST(opengl_shader_repeated_link_failures_preserve_active_program) {
    auto active = Device->CreateShaderProgram(Vertex, Fragment);
    active->Use();
    for (int i = 0; i < 32; ++i)
        CheckFailure(Vertex, MismatchedFragment, "линковки", 2, 1);
    glUseProgram(0);
}

TEST(opengl_shader_creation_failures_release_previous_stages) {
    for (int i = 0; i < 8; ++i) {
        CheckFailure(Vertex, Fragment, "glCreateShader", 1, 0, CreationFailure::Vertex);
        CheckFailure(Vertex, Fragment, "glCreateShader", 2, 0, CreationFailure::Fragment);
        CheckFailure(Vertex, Fragment, "glCreateProgram", 2, 1, CreationFailure::Program);
    }
}

TEST(opengl_shader_success_releases_stages_and_owns_linked_program) {
    Objects objects;
    auto program = Device->CreateShaderProgram(Vertex, Fragment);
    CHECK_TRUE(program != nullptr);
    CHECK_EQ(objects.ShaderCalls, 2);
    CHECK_EQ(objects.ProgramCalls, 1);
    CHECK_TRUE(glIsProgram(objects.Program));
    objects.CheckShadersDeleted();
    GLint linked = 0, attached = -1;
    glGetProgramiv(objects.Program, GL_LINK_STATUS, &linked);
    glGetProgramiv(objects.Program, GL_ATTACHED_SHADERS, &attached);
    CHECK_EQ(linked, GLint(GL_TRUE));
    CHECK_EQ(attached, 0);
    program->Use();
    GLint current = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &current);
    CHECK_EQ(GLuint(current), objects.Program);
    glUseProgram(0);
    program.reset();
    objects.CheckAllDeleted();
    CHECK_EQ(glGetError(), GLenum(GL_NO_ERROR));
}

int main() {
    try {
        Log::Init("sage_opengl_shader_lifetime_tests.log");
        Window::Params params;
        params.Hidden = true;
        params.VSync = false;
        Window window(64, 64, "sage_opengl_shader_lifetime_tests", params);
        auto device = sage::rhi::GraphicsDevice::Create(sage::rhi::Backend::OpenGL);
        device->Init(reinterpret_cast<sage::rhi::ProcLoader>(glfwGetProcAddress));
        Device = device.get();
        const int result = sagetest::RunAll();
        Device = nullptr;
        return result;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "OpenGL shader lifetime test failed: %s\n", e.what());
        return 1;
    }
}
