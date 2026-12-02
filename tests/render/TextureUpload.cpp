#include <glad/glad.h>
#include <GLFW/glfw3.h>

#include "sage/core/Log.h"
#include "sage/core/Window.h"
#include "sage/render/Texture.h"
#include "sage/rhi/GraphicsDevice.h"

#include <array>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

enum class UploadStep { Image, Mipmaps };

// Interpose only the targeted upload call and glGetError. Readback, object
// allocation and deletion still run on the real OpenGL context.
class UploadFault {
public:
    explicit UploadFault(UploadStep step) {
        s_current = this;
        glad_glGetError = GetError;
        if (step == UploadStep::Image) glad_glTexImage2D = FailImage;
        else glad_glGenerateMipmap = FailMipmaps;
    }

    ~UploadFault() {
        glad_glGetError = m_getError;
        glad_glTexImage2D = m_texImage;
        glad_glGenerateMipmap = m_generateMipmap;
        s_current = nullptr;
    }

    GLuint FailedTexture = 0;

private:
    static void RecordFailure() {
        GLint binding = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &binding);
        s_current->FailedTexture = static_cast<GLuint>(binding);
        s_current->m_pendingError = true;
    }

    static void APIENTRY FailImage(GLenum, GLint, GLint, GLsizei, GLsizei, GLint,
                                   GLenum, GLenum, const void*) {
        RecordFailure();
    }

    static void APIENTRY FailMipmaps(GLenum) { RecordFailure(); }

    static GLenum APIENTRY GetError() {
        if (s_current->m_pendingError) {
            s_current->m_pendingError = false;
            return GL_OUT_OF_MEMORY;
        }
        return s_current->m_getError();
    }

    static inline UploadFault* s_current = nullptr;
    PFNGLGETERRORPROC m_getError = glad_glGetError;
    PFNGLTEXIMAGE2DPROC m_texImage = glad_glTexImage2D;
    PFNGLGENERATEMIPMAPPROC m_generateMipmap = glad_glGenerateMipmap;
    bool m_pendingError = false;
};

void Require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template <size_t N>
void CheckPixels(GLint level, const std::array<unsigned char, N>& expected) {
    GLint width = 0;
    GLint height = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, level, GL_TEXTURE_WIDTH, &width);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, level, GL_TEXTURE_HEIGHT, &height);
    Require(width > 0 && height > 0 && static_cast<size_t>(width) * height * 4 == N,
            "unexpected readback dimensions");
    std::array<unsigned char, N> actual{};
    glGetTexImage(GL_TEXTURE_2D, level, GL_RGBA, GL_UNSIGNED_BYTE, actual.data());
    Require(glGetError() == GL_NO_ERROR && actual == expected, "unexpected readback pixels");
}

void CheckReplacementRollback() {
    const std::array<unsigned char, 4> oldPixels{{10, 20, 30, 255}};
    const std::array<unsigned char, 16> newPixels{{
        41, 52, 63, 255, 41, 52, 63, 255, 41, 52, 63, 255, 41, 52, 63, 255
    }};
    Texture texture(oldPixels.data(), 1, 1, TextureFilter::Nearest, false);
    const auto original = static_cast<GLuint>(texture.NativeHandle());
    texture.Bind();
    glPixelStorei(GL_UNPACK_ALIGNMENT, 8);

    for (const auto step : {UploadStep::Image, UploadStep::Mipmaps}) {
        GLuint failed = 0;
        std::string error;
        {
            UploadFault fault(step);
            try {
                texture.ReplacePixels(newPixels.data(), 2, 2, TextureFilter::Trilinear, true);
            } catch (const std::runtime_error& e) {
                error = e.what();
            }
            failed = fault.FailedTexture;
        }
        const char* operation = step == UploadStep::Image ? "glTexImage2D" : "glGenerateMipmap";
        Require(error.find(operation) != std::string::npos &&
                error.find("GL_OUT_OF_MEMORY") != std::string::npos,
                "replacement did not report the injected OpenGL failure");
        Require(failed && failed != original && !glIsTexture(failed), "partial texture leaked");
        Require(texture.NativeHandle() == original && texture.Width() == 1 && texture.Height() == 1 &&
                texture.Filter() == TextureFilter::Nearest && !texture.HasMipmaps(),
                "failed replacement changed the published texture");
        GLint binding = 0;
        GLint alignment = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &binding);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
        Require(static_cast<GLuint>(binding) == original && alignment == 8,
                "failed replacement changed GL binding or unpack alignment");
        CheckPixels(0, oldPixels);
    }

    glEnable(GL_TEXTURE_2D); // Invalid in a core context; belongs to the preceding operation.
    texture.ReplacePixels(newPixels.data(), 2, 2, TextureFilter::Trilinear, true);
    Require(texture.NativeHandle() != original && !glIsTexture(original) &&
            texture.Width() == 2 && texture.Height() == 2 && texture.HasMipmaps(),
            "successful retry did not replace and release the old texture");
    texture.Bind();
    CheckPixels(0, newPixels);
    CheckPixels(1, std::array<unsigned char, 4>{{41, 52, 63, 255}});
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
}

void CheckDriverRejection(sage::rhi::GraphicsDevice& device) {
    GLint maxSize = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxSize);
    sage::rhi::Texture2DDesc desc;
    desc.Width = maxSize + 1;
    desc.Height = 1;
    desc.Float32 = true;
    std::string error;
    try {
        device.CreateTexture2D(desc, nullptr);
    } catch (const std::runtime_error& e) {
        error = e.what();
    }
    Require(error.find("glTexImage2D") != std::string::npos &&
            error.find("GL_INVALID_VALUE") != std::string::npos,
            "oversized float texture did not report the driver error");
    Require(glGetError() == GL_NO_ERROR, "upload failure left a pending GL error");
}

class UnpackFixture {
public:
    explicit UnpackFixture(GLint alignment) {
        for (size_t i = 0; i < Parameters.size(); ++i) glGetIntegerv(Parameters[i], &m_previous[i]);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &m_previousBuffer);
        glGenBuffers(1, &m_buffer);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, m_buffer);
        glBufferData(GL_PIXEL_UNPACK_BUFFER, 256, nullptr, GL_STREAM_DRAW);
        Expected = {{alignment, 19, 2, 3, GL_TRUE}};
        for (size_t i = 0; i < Parameters.size(); ++i) glPixelStorei(Parameters[i], Expected[i]);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &m_binding);
    }
    ~UnpackFixture() {
        for (size_t i = 0; i < Parameters.size(); ++i) glPixelStorei(Parameters[i], m_previous[i]);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, GLuint(m_previousBuffer));
        glDeleteBuffers(1, &m_buffer);
        glBindTexture(GL_TEXTURE_2D, GLuint(m_binding));
    }
    void Check() const {
        for (size_t i = 0; i < Parameters.size(); ++i) {
            GLint value = -1;
            glGetIntegerv(Parameters[i], &value);
            Require(value == Expected[i], "upload changed caller pixel unpack state");
        }
        GLint buffer = 0, binding = 0;
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &buffer);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &binding);
        Require(GLuint(buffer) == m_buffer && binding == m_binding,
                "upload changed caller PBO or texture binding");
    }
private:
    static constexpr std::array<GLenum, 5> Parameters{{GL_UNPACK_ALIGNMENT, GL_UNPACK_ROW_LENGTH,
        GL_UNPACK_SKIP_ROWS, GL_UNPACK_SKIP_PIXELS, GL_UNPACK_SWAP_BYTES}};
    std::array<GLint, 5> m_previous{}, Expected{};
    GLint m_previousBuffer = 0, m_binding = 0;
    GLuint m_buffer = 0;
};

void CheckRgbPixels(sage::rhi::Texture2D& texture, const std::vector<unsigned char>& rgb) {
    texture.Bind(0);
    std::vector<unsigned char> rgba(rgb.size() / 3 * 4);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    Require(glGetError() == GL_NO_ERROR, "RGB readback failed");
    for (size_t i = 0; i < rgb.size() / 3; ++i) {
        for (size_t channel = 0; channel < 3; ++channel)
            Require(rgba[i * 4 + channel] == rgb[i * 3 + channel], "packed RGB pixel mismatch");
        Require(rgba[i * 4 + 3] == 255, "unexpected RGB readback alpha");
    }
}

void CheckPackedRgb(sage::rhi::GraphicsDevice& device) {
    sage::rhi::Texture2DDesc sentinelDesc;
    sentinelDesc.Width = sentinelDesc.Height = 1;
    sentinelDesc.GenerateMipmaps = false;
    auto sentinel = device.CreateTexture2D(sentinelDesc, nullptr);
    for (int repeat = 0; repeat < 8; ++repeat) {
        for (int width : {1, 3, 5, 7}) {
            for (GLint alignment : {1, 2, 4, 8}) {
                sentinel->Bind(0);
                UnpackFixture caller(alignment);
                std::vector<unsigned char> rgb(size_t(width) * 3 * 3);
                for (size_t i = 0; i < rgb.size(); ++i) rgb[i] = (unsigned char)((i * 17 + repeat) % 256);
                sage::rhi::Texture2DDesc desc;
                desc.Width = width;
                desc.Height = 3;
                desc.Channels = 3;
                desc.GenerateMipmaps = false;
                auto texture = device.CreateTexture2D(desc, rgb.data());
                caller.Check();
                CheckRgbPixels(*texture, rgb);
                for (auto& value : rgb) value ^= 0xff;
                sentinel->Bind(0);
                Require(texture->Update(rgb.data()), "packed RGB update failed");
                caller.Check();
                CheckRgbPixels(*texture, rgb);
                sentinel->Bind(0);
                for (auto step : {UploadStep::Image, UploadStep::Mipmaps}) {
                    std::string error;
                    desc.GenerateMipmaps = true;
                    {
                        UploadFault fault(step);
                        try { device.CreateTexture2D(desc, rgb.data()); }
                        catch (const std::runtime_error& e) { error = e.what(); }
                        Require(fault.FailedTexture && !glIsTexture(fault.FailedTexture),
                                "failed RGB upload leaked a texture");
                    }
                    Require(!error.empty(), "injected RGB upload failure was not reported");
                    caller.Check();
                }
            }
        }
    }
}

} // namespace

int main() {
    try {
        Log::Init("sage_opengl_texture_upload_tests.log");
        Window::Params params;
        params.Hidden = true;
        params.VSync = false;
        Window window(64, 64, "sage_opengl_texture_upload_tests", params);
        auto device = sage::rhi::GraphicsDevice::Create(sage::rhi::Backend::OpenGL);
        device->Init(reinterpret_cast<sage::rhi::ProcLoader>(glfwGetProcAddress));
        sage::rhi::GraphicsDevice::SetCurrent(device.get());

        CheckReplacementRollback();
        CheckDriverRejection(*device);
        CheckPackedRgb(*device);
        sage::rhi::GraphicsDevice::SetCurrent(nullptr);
        std::puts("OpenGL texture upload rollback and readback passed");
    } catch (const std::exception& e) {
        sage::rhi::GraphicsDevice::SetCurrent(nullptr);
        std::fprintf(stderr, "OpenGL texture upload test failed: %s\n", e.what());
        return 1;
    }
}
