#include "rhi/opengl/OpenGLResources.h"
#include "rhi/opengl/GLDebug.h"
#include "sage/core/Log.h"
#include "sage/core/Stats.h"
#include "sage/core/Config.h"
#include <algorithm>
#include <cstring>
#include <glad/glad.h>
#include <glm/gtc/type_ptr.hpp>
#include <stdexcept>
#include <utility>

namespace sage::rhi {

// ============================================================================
//  GLShaderProgram
// ============================================================================

namespace {
// Constructor failure never invokes ~GLShaderProgram. Keep every unpublished
// GL name under local ownership, including while building diagnostics.
template <bool Program>
class PendingGLObject {
public:
    explicit PendingGLObject(GLuint id) noexcept : m_id(id) {}
    ~PendingGLObject() {
        if (!m_id) return;
        if constexpr (Program) glDeleteProgram(m_id);
        else glDeleteShader(m_id);
    }
    PendingGLObject(const PendingGLObject&) = delete;
    PendingGLObject& operator=(const PendingGLObject&) = delete;
    GLuint Id() const noexcept { return m_id; }
    GLuint Release() noexcept { return std::exchange(m_id, 0); }
private:
    GLuint m_id;
};
using PendingShader = PendingGLObject<false>;
using PendingProgram = PendingGLObject<true>;
} // namespace

unsigned int GLShaderProgram::Compile(unsigned int type, const std::string& source) {
    PendingShader shader(glCreateShader(type));
    const GLuint id = shader.Id();
    if (!id) throw std::runtime_error("glCreateShader failed");
    const char* src = source.c_str();
    glShaderSource(id, 1, &src, nullptr);
    glCompileShader(id);

    int success = 0;
    glGetShaderiv(id, GL_COMPILE_STATUS, &success);
    if (!success) {
        char info[1024]{};
        glGetShaderInfoLog(id, 1024, nullptr, info);
        std::string kind = (type == GL_VERTEX_SHADER) ? "VERTEX" : "FRAGMENT";
        LOG_ERROR("RHI") << "Ошибка компиляции шейдера (" << kind << "): " << info;
        throw std::runtime_error("Ошибка компиляции шейдера (" + kind + "): " + info);
    }
    return shader.Release();
}

GLShaderProgram::GLShaderProgram(const std::string& vertexSrc, const std::string& fragmentSrc) {
    PendingShader vShader(Compile(GL_VERTEX_SHADER, vertexSrc));
    PendingShader fShader(Compile(GL_FRAGMENT_SHADER, fragmentSrc));

    PendingProgram program(glCreateProgram());
    if (!program.Id()) throw std::runtime_error("glCreateProgram failed");
    glAttachShader(program.Id(), vShader.Id());
    glAttachShader(program.Id(), fShader.Id());
    glLinkProgram(program.Id());

    int success = 0;
    glGetProgramiv(program.Id(), GL_LINK_STATUS, &success);
    if (!success) {
        char info[1024]{};
        glGetProgramInfoLog(program.Id(), 1024, nullptr, info);
        LOG_ERROR("RHI") << "Ошибка линковки шейдерной программы: " << info;
        throw std::runtime_error(std::string("Ошибка линковки шейдерной программы: ") + info);
    }

    glDetachShader(program.Id(), vShader.Id());
    glDetachShader(program.Id(), fShader.Id());
    m_id = program.Release();
}

GLShaderProgram::~GLShaderProgram() {
    if (m_id) glDeleteProgram(m_id);
}

void GLShaderProgram::Use() const { glUseProgram(m_id); }

int GLShaderProgram::Loc(const std::string& name) const {
    auto it = m_uniformLocations.find(name);
    if (it != m_uniformLocations.end()) return it->second;
    int loc = glGetUniformLocation(m_id, name.c_str());
    m_uniformLocations.emplace(name, loc); // -1 (нет такой униформы) тоже кэшируем
    return loc;
}

void GLShaderProgram::SetMat4(const std::string& name, const glm::mat4& v) const {
    glUniformMatrix4fv(Loc(name), 1, GL_FALSE, glm::value_ptr(v));
}
void GLShaderProgram::SetMat4Array(const std::string& name, const glm::mat4* v, int count) const {
    if (count <= 0) return;
    glUniformMatrix4fv(Loc(name), count, GL_FALSE, glm::value_ptr(v[0]));
}
void GLShaderProgram::SetIntArray(const std::string& name, const int* v, int count) const {
    if (count <= 0) return;
    glUniform1iv(Loc(name), count, v);
}
void GLShaderProgram::SetFloatArray(const std::string& name, const float* v, int count) const {
    if (count <= 0) return;
    glUniform1fv(Loc(name), count, v);
}
void GLShaderProgram::SetVec4(const std::string& name, const glm::vec4& v) const {
    glUniform4fv(Loc(name), 1, glm::value_ptr(v));
}
void GLShaderProgram::SetVec3(const std::string& name, const glm::vec3& v) const {
    glUniform3fv(Loc(name), 1, glm::value_ptr(v));
}
void GLShaderProgram::SetVec2(const std::string& name, const glm::vec2& v) const {
    glUniform2fv(Loc(name), 1, glm::value_ptr(v));
}
void GLShaderProgram::SetFloat(const std::string& name, float v) const {
    glUniform1f(Loc(name), v);
}
void GLShaderProgram::SetInt(const std::string& name, int v) const {
    glUniform1i(Loc(name), v);
}

// ============================================================================
//  GLGeometry
// ============================================================================

namespace {
void ApplyAttributes(const std::vector<VertexAttribute>& attrs, int stride, bool perInstance, size_t baseOffset = 0) {
    for (const VertexAttribute& a : attrs) {
        glEnableVertexAttribArray(a.Location);
        switch (a.Type) {
            case AttribType::Float:
                glVertexAttribPointer(a.Location, a.Components, GL_FLOAT, GL_FALSE,
                                      stride, (const void*)(baseOffset + static_cast<size_t>(a.Offset)));
                break;
            case AttribType::UByteNorm:
                glVertexAttribPointer(a.Location, a.Components, GL_UNSIGNED_BYTE, GL_TRUE,
                                      stride, (const void*)(baseOffset + static_cast<size_t>(a.Offset)));
                break;
            case AttribType::UInt:
                // IPointer: целые доходят до шейдера целыми, без перевода в float.
                glVertexAttribIPointer(a.Location, a.Components, GL_UNSIGNED_INT, stride,
                                       (const void*)(baseOffset + static_cast<size_t>(a.Offset)));
                break;
        }
        if (perInstance) glVertexAttribDivisor(a.Location, 1); // атрибут продвигается раз на инстанс
    }
}
} // namespace

GLGeometry::GLGeometry(const VertexLayout& layout)
    : m_instanceAttributes(layout.InstanceAttributes), m_instanceStride(layout.InstanceStride) {
    glGenVertexArrays(1, &m_vao);
    glGenBuffers(1, &m_vbo);
    glBindVertexArray(m_vao);

    // Указатели атрибутов можно настраивать до заливки данных — буфер лишь
    // должен быть привязан. Данные придут позже через SetVertexData.
    glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
    ApplyAttributes(layout.Attributes, layout.Stride, /*perInstance=*/false);

    if (!layout.InstanceAttributes.empty()) {
        glGenBuffers(1, &m_instanceVbo);
        glBindBuffer(GL_ARRAY_BUFFER, m_instanceVbo);
        ApplyAttributes(layout.InstanceAttributes, layout.InstanceStride, /*perInstance=*/true);
    }

    glBindVertexArray(0);
}

GLGeometry::~GLGeometry() {
    if (m_instanceVbo) glDeleteBuffers(1, &m_instanceVbo);
    if (m_ebo) glDeleteBuffers(1, &m_ebo);
    if (m_vbo) glDeleteBuffers(1, &m_vbo);
    if (m_vao) glDeleteVertexArrays(1, &m_vao);
}

void GLGeometry::SetVertexData(const void* data, size_t bytes, bool dynamic) {
    glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)bytes, data, dynamic ? GL_DYNAMIC_DRAW : GL_STATIC_DRAW);
}

void GLGeometry::SetIndexData(const unsigned int* indices, size_t count, bool dynamic) {
    // Привязка EBO — часть состояния VAO, поэтому заливаем при привязанном VAO.
    glBindVertexArray(m_vao);
    if (!m_ebo) glGenBuffers(1, &m_ebo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(count * sizeof(unsigned int)), indices,
                 dynamic ? GL_DYNAMIC_DRAW : GL_STATIC_DRAW);
    glBindVertexArray(0);
}

void GLGeometry::SetInstanceData(const void* data, size_t bytes) {
    glBindBuffer(GL_ARRAY_BUFFER, m_instanceVbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)bytes, data, GL_STREAM_DRAW); // перезаливается каждый кадр
}

void GLGeometry::DrawIndexed(size_t indexCount) const {
    ++g_renderStats.DrawCalls;
    glBindVertexArray(m_vao);
    glDrawElements(GL_TRIANGLES, (GLsizei)indexCount, GL_UNSIGNED_INT, 0);
    glBindVertexArray(0);
}

void GLGeometry::DrawIndexedRange(size_t firstIndex, size_t indexCount) const {
    ++g_renderStats.DrawCalls;
    glBindVertexArray(m_vao);
    // Смещение — в БАЙТАХ внутри индексного буфера (u32-индексы).
    glDrawElements(GL_TRIANGLES, (GLsizei)indexCount, GL_UNSIGNED_INT,
                   (const void*)(firstIndex * sizeof(unsigned int)));
    glBindVertexArray(0);
}

void GLGeometry::DrawArrays(size_t vertexCount) const {
    ++g_renderStats.DrawCalls;
    glBindVertexArray(m_vao);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)vertexCount);
    glBindVertexArray(0);
}

void GLGeometry::DrawInstanced(size_t vertexCount, size_t instanceCount) const {
    if (!sage::EngineConfig::Get().GpuInstancing) {
        DrawIndividual(0, vertexCount, instanceCount, false);
        return;
    }
    ++g_renderStats.DrawCalls;
    glBindVertexArray(m_vao);
    glDrawArraysInstanced(GL_TRIANGLES, 0, (GLsizei)vertexCount, (GLsizei)instanceCount);
    glBindVertexArray(0);
}

void GLGeometry::DrawIndexedInstanced(size_t indexCount, size_t instanceCount) const {
    if (!sage::EngineConfig::Get().GpuInstancing) {
        DrawIndividual(0, indexCount, instanceCount, true);
        return;
    }
    ++g_renderStats.DrawCalls;
    glBindVertexArray(m_vao);
    glDrawElementsInstanced(GL_TRIANGLES, (GLsizei)indexCount, GL_UNSIGNED_INT, 0, (GLsizei)instanceCount);
    glBindVertexArray(0);
}

void GLGeometry::DrawIndexedInstancedRange(size_t firstIndex, size_t indexCount,
                                           size_t instanceCount) const {
    if (!sage::EngineConfig::Get().GpuInstancing) {
        DrawIndividual(firstIndex, indexCount, instanceCount, true);
        return;
    }
    ++g_renderStats.DrawCalls;
    glBindVertexArray(m_vao);
    // Смещение — в БАЙТАХ внутри индексного буфера (u32-индексы), как и у
    // DrawIndexedRange.
    glDrawElementsInstanced(GL_TRIANGLES, (GLsizei)indexCount, GL_UNSIGNED_INT,
                            (const void*)(firstIndex * sizeof(unsigned int)),
                            (GLsizei)instanceCount);
    glBindVertexArray(0);
}

// Rebase the instance attributes onto one record, then issue an ordinary draw.
// This single fallback covers meshes, custom shaders, every shadow pass and
// particle geometry (which bypasses Mesh). No duplicate shader/material logic.
void GLGeometry::DrawIndividual(size_t firstIndex, size_t count, size_t instances, bool indexed) const {
    glBindVertexArray(m_vao);
    glBindBuffer(GL_ARRAY_BUFFER, m_instanceVbo);
    for (size_t i = 0; i < instances; ++i) {
        ApplyAttributes(m_instanceAttributes, m_instanceStride, true, i * m_instanceStride);
        ++g_renderStats.DrawCalls;
        if (indexed)
            glDrawElements(GL_TRIANGLES, (GLsizei)count, GL_UNSIGNED_INT,
                           (const void*)(firstIndex * sizeof(unsigned int)));
        else
            glDrawArrays(GL_TRIANGLES, 0, (GLsizei)count);
    }
    // Preserve the VAO contract for another pass and for toggling back on.
    ApplyAttributes(m_instanceAttributes, m_instanceStride, true);
    glBindVertexArray(0);
}

void GLGeometry::DrawLines(size_t vertexCount) const {
    ++g_renderStats.DrawCalls;
    glBindVertexArray(m_vao);
    glDrawArrays(GL_LINES, 0, (GLsizei)vertexCount);
    glBindVertexArray(0);
}

// ============================================================================
//  GLTexture2D
// ============================================================================

// Токены расширения GL_EXT_texture_filter_anisotropic: core только с GL 4.6,
// а glad сгенерирован под 3.3 — определяем сами (функции не нужны, это просто
// enum-значения для glTexParameterf/glGetFloatv).
#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#endif
#ifndef GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT 0x84FF
#endif

namespace {
bool SupportsAnisotropy() {
    if (GLVersion.major > 4 || (GLVersion.major == 4 && GLVersion.minor >= 6)) return true;
    GLint count = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &count);
    for (GLint i = 0; i < count; ++i) {
        const auto* name = reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, i));
        if (name && (std::strcmp(name, "GL_EXT_texture_filter_anisotropic") == 0 ||
                     std::strcmp(name, "GL_ARB_texture_filter_anisotropic") == 0)) {
            return true;
        }
    }
    return false;
}
} // namespace

float QueryMaxAnisotropy() {
    static const float cached = [] {
        GLfloat value = 1.0f;
        if (SupportsAnisotropy()) glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &value);
        return std::max(1.0f, value);
    }();
    return cached;
}

namespace {
// Hold the unpublished texture name and restore the caller's GL state on both paths.
struct PendingTexture2D {
    GLint PreviousBinding = 0;
    GLint PreviousUnpackAlignment = 4;
    GLint PreviousRowLength = 0;
    GLint PreviousSkipRows = 0;
    GLint PreviousSkipPixels = 0;
    GLint PreviousSwapBytes = GL_FALSE;
    GLint PreviousUnpackBuffer = 0;
    GLuint Id = 0;

    PendingTexture2D() {
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &PreviousBinding);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &PreviousUnpackAlignment);
        glGetIntegerv(GL_UNPACK_ROW_LENGTH, &PreviousRowLength);
        glGetIntegerv(GL_UNPACK_SKIP_ROWS, &PreviousSkipRows);
        glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &PreviousSkipPixels);
        glGetIntegerv(GL_UNPACK_SWAP_BYTES, &PreviousSwapBytes);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &PreviousUnpackBuffer);
        // RHI accepts tightly packed client memory, independent of caller state.
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
        glPixelStorei(GL_UNPACK_SWAP_BYTES, GL_FALSE);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    }

    ~PendingTexture2D() {
        glPixelStorei(GL_UNPACK_ALIGNMENT, PreviousUnpackAlignment);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, PreviousRowLength);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, PreviousSkipRows);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, PreviousSkipPixels);
        glPixelStorei(GL_UNPACK_SWAP_BYTES, PreviousSwapBytes);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, static_cast<GLuint>(PreviousUnpackBuffer));
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(PreviousBinding));
        if (Id) glDeleteTextures(1, &Id);
    }
};

void RequireTextureSuccess(const char* operation) {
    const GLenum error = glGetError();
    if (error == GL_NO_ERROR) return;
    CheckGlError(operation, __FILE__, __LINE__);
    throw std::runtime_error(std::string("OpenGL texture 2D: ") + operation + ": " +
                             GlErrorName(error));
}

GLenum FormatFromChannels(int channels) {
    if (channels == 1) return GL_RED;
    if (channels == 4) return GL_RGBA;
    return GL_RGB;
}

void ApplyFilter2D(Filter filter, bool mipmaps) {
    GLenum magFilter = (filter == Filter::Nearest) ? GL_NEAREST : GL_LINEAR;

    GLenum minFilter;
    if (!mipmaps) {
        minFilter = magFilter; // без мипмапов MIPMAP-варианты недоступны
    } else {
        switch (filter) {
            case Filter::Nearest:  minFilter = GL_NEAREST_MIPMAP_NEAREST; break;
            case Filter::Bilinear: minFilter = GL_LINEAR_MIPMAP_NEAREST; break;
            case Filter::Trilinear:
            case Filter::Anisotropic:
            default: minFilter = GL_LINEAR_MIPMAP_LINEAR; break;
        }
    }

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, minFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, magFilter);

    if (filter == Filter::Anisotropic && mipmaps) {
        const float maxLevel = QueryMaxAnisotropy();
        if (maxLevel > 1.0f) {
            const float level = std::min(4.0f, maxLevel); // 4x — баланс качество/цена
            glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, level);
        }
    }
}
} // namespace

GLTexture2D::GLTexture2D(const Texture2DDesc& desc, const void* pixels) {
    if (desc.Width <= 0 || desc.Height <= 0 ||
        (desc.Channels != 1 && desc.Channels != 3 && desc.Channels != 4)) {
        throw std::runtime_error("OpenGL texture 2D: invalid dimensions or channel count");
    }

    CheckGlError("before texture 2D creation", __FILE__, __LINE__);
    PendingTexture2D pending;
    glGenTextures(1, &pending.Id);
    RequireTextureSuccess("glGenTextures");
    if (!pending.Id) throw std::runtime_error("OpenGL texture 2D: glGenTextures returned zero");
    glBindTexture(GL_TEXTURE_2D, pending.Id);
    RequireTextureSuccess("upload setup");

    m_width = desc.Width;
    m_height = desc.Height;
    m_format = FormatFromChannels(desc.Channels);
    m_type = (desc.FloatPixels || desc.Float32) ? GL_FLOAT : GL_UNSIGNED_BYTE;

    GLenum internal = m_format;
    if (desc.Float32) {
        internal = desc.Channels == 4 ? GL_RGBA32F : (desc.Channels == 3 ? GL_RGB32F : GL_R32F);
    } else if (desc.FloatPixels) {
        internal = desc.Channels == 4 ? GL_RGBA16F : (desc.Channels == 3 ? GL_RGB16F : GL_R16F);
    } else if (desc.ShaderWrite) {
        internal = desc.Channels == 4 ? GL_RGBA8 : (desc.Channels == 3 ? GL_RGB8 : GL_R8);
    } else if (desc.Srgb && desc.Channels == 4) {
        internal = GL_SRGB8_ALPHA8;
    } else if (desc.Srgb && desc.Channels == 3) {
        internal = GL_SRGB8;
    }

    glTexImage2D(GL_TEXTURE_2D, 0, internal, m_width, m_height, 0, m_format, m_type, pixels);
    RequireTextureSuccess("glTexImage2D");
    if (!desc.Float32 && desc.GenerateMipmaps) {
        glGenerateMipmap(GL_TEXTURE_2D);
        RequireTextureSuccess("glGenerateMipmap");
    }

    GLenum wrap = (desc.WrapMode == Wrap::ClampEdge) ? GL_CLAMP_TO_EDGE : GL_REPEAT;
    if (desc.Float32) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        wrap = GL_CLAMP_TO_EDGE;
    } else {
        ApplyFilter2D(desc.FilterMode, desc.GenerateMipmaps);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
    RequireTextureSuccess("texture parameters");

    m_id = pending.Id;
    pending.Id = 0;
}

GLTexture2D::~GLTexture2D() {
    if (m_id) glDeleteTextures(1, &m_id);
}

void GLTexture2D::Bind(int unit) const {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, m_id);
}

bool GLTexture2D::Update(const void* pixels) {
    if (!m_id || !pixels) return false;
    PendingTexture2D state;
    glBindTexture(GL_TEXTURE_2D, m_id);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, m_width, m_height, m_format, m_type, pixels);
    return true;
}

// ============================================================================
//  GLTexture3D — объёмная float-текстура (GI-объём световых проб).
//  Трилинейная фильтрация + clamp: выборка между пробами интерполируется
//  аппаратно, за границей объёма — ближайшая проба (без заворота).
// ============================================================================

GLTexture3D::GLTexture3D(const Texture3DDesc& desc, const float* pixels) {
    GLenum internal, format;
    switch (desc.Channels) {
        case 1: internal = GL_R16F;    format = GL_RED;  break;
        case 3: internal = GL_RGB16F;  format = GL_RGB;  break;
        default: internal = GL_RGBA16F; format = GL_RGBA; break;
    }
    glGenTextures(1, &m_id);
    glBindTexture(GL_TEXTURE_3D, m_id);
    glTexImage3D(GL_TEXTURE_3D, 0, internal, desc.Width, desc.Height, desc.Depth,
                 0, format, GL_FLOAT, pixels);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    const GLenum wrap = desc.WrapMode == Wrap::Repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE;
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, wrap);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, wrap);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, wrap);
}

GLTexture3D::~GLTexture3D() {
    if (m_id) glDeleteTextures(1, &m_id);
}

void GLTexture3D::Bind(int unit) const {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_3D, m_id);
}

// ============================================================================
//  GLTextureCube
// ============================================================================

GLTextureCube::GLTextureCube(const CubeFacePixels faces[6]) {
    glGenTextures(1, &m_id);
    glBindTexture(GL_TEXTURE_CUBE_MAP, m_id);

    for (int i = 0; i < 6; ++i) {
        GLenum format = FormatFromChannels(faces[i].Channels);
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, format,
                     faces[i].Width, faces[i].Height, 0, format, GL_UNSIGNED_BYTE, faces[i].Pixels);
    }

    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
}

GLTextureCube::~GLTextureCube() {
    if (m_id) glDeleteTextures(1, &m_id);
}

void GLTextureCube::Bind(int unit) const {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_CUBE_MAP, m_id);
}

// ============================================================================
//  GLCubeRenderTarget
// ============================================================================

GLCubeRenderTarget::GLCubeRenderTarget(const CubeRenderTargetDesc& desc) {
    m_size = std::max(1, desc.Size);
    // Полная цепочка по умолчанию: мип выбирается шероховатостью, и обрывать
    // её значило бы обрывать шкалу «зеркало → матовое».
    int full = 1;
    while ((m_size >> full) > 0) ++full;
    m_mips = desc.MipLevels > 0 ? std::min(desc.MipLevels, full) : full;

    glGenTextures(1, &m_cube);
    glBindTexture(GL_TEXTURE_CUBE_MAP, m_cube);
    for (int face = 0; face < 6; ++face) {
        for (int mip = 0; mip < m_mips; ++mip) {
            const int s = std::max(1, m_size >> mip);
            glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, mip, GL_RGB16F, s, s, 0, GL_RGB,
                         GL_FLOAT, nullptr);
        }
    }
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER,
                    m_mips > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_BASE_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAX_LEVEL, m_mips - 1);
    // Швы между гранями. Без этого на каждом стыке куба видна светлая линия —
    // фильтрация у края грани не может дотянуться до соседней и повторяет
    // крайний тексель. На размытых мипах, где пятно фильтра шире грани, шов
    // становится толстым и заметным именно там, где отражение мягкое.
    glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);

    glGenFramebuffers(1, &m_fbo);
    if (desc.WithDepth) {
        glGenRenderbuffers(1, &m_depthRbo);
        glBindRenderbuffer(GL_RENDERBUFFER, m_depthRbo);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, m_size, m_size);
        m_depthSize = m_size;
    }
    glBindTexture(GL_TEXTURE_CUBE_MAP, 0);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);
}

GLCubeRenderTarget::~GLCubeRenderTarget() {
    if (m_fbo) glDeleteFramebuffers(1, &m_fbo);
    if (m_depthRbo) glDeleteRenderbuffers(1, &m_depthRbo);
    if (m_cube) glDeleteTextures(1, &m_cube);
}

void GLCubeRenderTarget::BindFace(int face, int mip) {
    if (face < 0 || face > 5) return;
    mip = std::max(0, std::min(mip, m_mips - 1));
    const int s = std::max(1, m_size >> mip);
    glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, m_cube, mip);
    if (m_depthRbo) {
        // Глубина переезжает под размер мипа: FBO требует совпадения размеров
        // вложений, а мипы мельче нулевого.
        if (m_depthSize != s) {
            glBindRenderbuffer(GL_RENDERBUFFER, m_depthRbo);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, s, s);
            m_depthSize = s;
        }
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, m_depthRbo);
    }
    glViewport(0, 0, s, s);
}

void GLCubeRenderTarget::GenerateMips() {
    if (m_mips <= 1) return;
    glBindTexture(GL_TEXTURE_CUBE_MAP, m_cube);
    glGenerateMipmap(GL_TEXTURE_CUBE_MAP);
    glBindTexture(GL_TEXTURE_CUBE_MAP, 0);
}

void GLCubeRenderTarget::Bind(int unit) const {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_CUBE_MAP, m_cube);
}

// ============================================================================
//  GLRenderTarget
// ============================================================================

namespace {
const GLRenderTarget* s_boundTarget = nullptr;   // таргет с G-буфером, привязанный сейчас
// G-вложение: RGBA8 — альбедо в [0,1] и нормаль, упакованная в [0,1], большего
// не требуют, а NaN в восьми битах не бывает (половинная точность пропустила
// бы мусор неосторожного шейдера в размытие GI).
unsigned int MakeGTex(int w, int h) {
    unsigned int t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}
const GLenum kOnlyColor[] = {GL_COLOR_ATTACHMENT0};
const GLenum kWithGBuffer[] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2};
} // namespace

const GLRenderTarget* GLRenderTarget::Current() { return s_boundTarget; }
void GLRenderTarget::ResetCurrent() { s_boundTarget = nullptr; }

// Привязан ли этот таргет на самом деле. Запомненный «текущий» мог устареть:
// буфер привязывают и мимо Bind (создание таргета, перенос MSAA, чужие кубы), и
// включать три вложения рисования у чужого буфера — ошибка GL.
static bool IsDrawBound(unsigned int fbo, unsigned int msFbo) {
    GLint bound = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &bound);
    return bound != 0 && ((unsigned)bound == fbo || (unsigned)bound == msFbo);
}

void GLRenderTarget::SetGBufferWrites(bool on) const {
    if (!m_gbuffer || !IsDrawBound(m_fbo, m_msFbo)) return;
    glDrawBuffers(on ? 3 : 1, on ? kWithGBuffer : kOnlyColor);
}

void GLRenderTarget::ClearGBuffer() const {
    if (!m_gbuffer || !IsDrawBound(m_fbo, m_msFbo)) return;
    // glClearBuffer чистит вложение по номеру в списке рисования — на миг
    // включаем все три. Ноль в альфе — «поверхности нет».
    glDrawBuffers(3, kWithGBuffer);
    const float zero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    glClearBufferfv(GL_COLOR, 1, zero);
    glClearBufferfv(GL_COLOR, 2, zero);
    glDrawBuffers(1, kOnlyColor);
}

GLRenderTarget::GLRenderTarget(const RenderTargetDesc& desc)
    : m_kind(desc.Kind), m_width(desc.Width), m_height(desc.Height),
      m_gbuffer(desc.GBuffer && desc.Kind == RenderTargetKind::ColorHDRWithDepth) {
    // MSAA имеет смысл только там, где растеризуется геометрия. У буферов
    // пост-эффектов её нет, у карты теней усреднять глубину нельзя.
    if (desc.Kind == RenderTargetKind::ColorHDRWithDepth && desc.Samples > 1) {
        GLint maxSamples = 1;
        glGetIntegerv(GL_MAX_SAMPLES, &maxSamples);
        m_samples = std::min(desc.Samples, (int)std::max(maxSamples, 1));
        if (m_samples != desc.Samples) {
            LOG_INFO("RHI") << "MSAA " << desc.Samples << "x недоступен, взято " << m_samples << "x";
        }
    }
    CreateStorage();
}

GLRenderTarget::~GLRenderTarget() {
    DestroyStorage();
}

void GLRenderTarget::CreateStorage() {
    glGenFramebuffers(1, &m_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);

    if (m_kind == RenderTargetKind::ColorHDRWithDepth || m_kind == RenderTargetKind::ColorHDR) {
        // Цвет — float-текстура (HDR: значения не обрезаются в [0,1], что нужно
        // тон-маппингу). ColorHDRWithDepth вдобавок держит depth-ТЕКСТУРУ (не
        // renderbuffer), чтобы её можно было сэмплировать в SSAO (DepthTextureHandle).
        // ColorHDR — только цвет (промежуточные буферы пост-эффектов, глубина не нужна).
        glGenTextures(1, &m_colorTex);
        glBindTexture(GL_TEXTURE_2D, m_colorTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, m_width, m_height, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_colorTex, 0);

        if (m_kind == RenderTargetKind::ColorHDRWithDepth) {
            glGenTextures(1, &m_depthTex);
            glBindTexture(GL_TEXTURE_2D, m_depthTex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, m_width, m_height, 0,
                         GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, m_depthTex, 0);
        }
        if (m_gbuffer) {
            m_albedoTex = MakeGTex(m_width, m_height);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, m_albedoTex, 0);
            m_normalTex = MakeGTex(m_width, m_height);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT2, GL_TEXTURE_2D, m_normalTex, 0);
            glDrawBuffers(1, kOnlyColor);
        }
    } else { // DepthOnly (карта теней)
        glGenTextures(1, &m_depthTex);
        glBindTexture(GL_TEXTURE_2D, m_depthTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, m_width, m_height, 0,
                     GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        // За пределами таргета считаем «полностью освещено»: граничный тексель
        // глубины = 1.0, сравнение никогда не даст тень вне покрытия.
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
        float border[] = {1.0f, 1.0f, 1.0f, 1.0f};
        glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, border);

        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, m_depthTex, 0);
        // Без color-attachment FBO считается неполным, пока явно не отключить
        // чтение/запись цвета.
        glDrawBuffer(GL_NONE);
        glReadBuffer(GL_NONE);
    }

    // Многосэмпловая пара к обычным вложениям. Рисование идёт СЮДА, а Resolve
    // переносит результат в текстуры выше — их и читает весь пост-процесс.
    if (m_samples > 1) {
        glGenFramebuffers(1, &m_msFbo);
        glBindFramebuffer(GL_FRAMEBUFFER, m_msFbo);

        // Renderbuffer, а не многосэмпловая текстура: сэмплировать её мы всё
        // равно не будем (для этого есть разрешённая копия), а renderbuffer
        // проще и поддерживается шире.
        glGenRenderbuffers(1, &m_msColor);
        glBindRenderbuffer(GL_RENDERBUFFER, m_msColor);
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, m_samples, GL_RGBA16F, m_width, m_height);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, m_msColor);

        glGenRenderbuffers(1, &m_msDepth);
        glBindRenderbuffer(GL_RENDERBUFFER, m_msDepth);
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, m_samples, GL_DEPTH_COMPONENT24,
                                         m_width, m_height);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, m_msDepth);
        if (m_gbuffer) {
            glGenRenderbuffers(1, &m_msAlbedo);
            glBindRenderbuffer(GL_RENDERBUFFER, m_msAlbedo);
            glRenderbufferStorageMultisample(GL_RENDERBUFFER, m_samples, GL_RGBA8, m_width, m_height);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_RENDERBUFFER, m_msAlbedo);
            glGenRenderbuffers(1, &m_msNormal);
            glBindRenderbuffer(GL_RENDERBUFFER, m_msNormal);
            glRenderbufferStorageMultisample(GL_RENDERBUFFER, m_samples, GL_RGBA8, m_width, m_height);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT2, GL_RENDERBUFFER, m_msNormal);
            glDrawBuffers(1, kOnlyColor);
        }

        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            LOG_ERROR("RHI") << "Многосэмпловый рендер-таргет неполный — MSAA отключён";
            glDeleteFramebuffers(1, &m_msFbo);
            glDeleteRenderbuffers(1, &m_msColor);
            glDeleteRenderbuffers(1, &m_msDepth);
            if (m_msAlbedo) glDeleteRenderbuffers(1, &m_msAlbedo);
            if (m_msNormal) glDeleteRenderbuffers(1, &m_msNormal);
            m_msFbo = m_msColor = m_msDepth = m_msAlbedo = m_msNormal = 0;
            m_samples = 1;
        }
        glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
    }

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        LOG_ERROR("RHI") << "Рендер-таргет неполный (incomplete framebuffer)";
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void GLRenderTarget::Resolve() {
    if (m_samples <= 1 || !m_msFbo) return;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, m_msFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_fbo);
    // Цвет и глубина переносятся РАЗНЫМИ вызовами: цвет можно фильтровать при
    // масштабировании, глубину — нет, и GL требует для неё строго GL_NEAREST.
    // Размеры совпадают, поэтому фильтр здесь ни на что не влияет, но правило
    // всё равно обязано соблюдаться — иначе blit молча ничего не сделает.
    glBlitFramebuffer(0, 0, m_width, m_height, 0, 0, m_width, m_height,
                      GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBlitFramebuffer(0, 0, m_width, m_height, 0, 0, m_width, m_height,
                      GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    // Вложения G-буфера — каждое своим переносом: blit цвета берёт ОДНО
    // вложение чтения (glReadBuffer) и пишет во все включённые для рисования.
    if (m_gbuffer && m_msAlbedo) {
        for (int i = 1; i <= 2; ++i) {
            const GLenum att = GL_COLOR_ATTACHMENT0 + i;
            glReadBuffer(att);
            glDrawBuffers(1, &att);
            glBlitFramebuffer(0, 0, m_width, m_height, 0, 0, m_width, m_height,
                              GL_COLOR_BUFFER_BIT, GL_NEAREST);
        }
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        glDrawBuffers(1, kOnlyColor);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, m_msFbo);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        glDrawBuffers(1, kOnlyColor);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    s_boundTarget = nullptr;
}

void GLRenderTarget::DestroyStorage() {
    if (m_colorTex) glDeleteTextures(1, &m_colorTex);
    if (m_depthTex) glDeleteTextures(1, &m_depthTex);
    if (m_depthRbo) glDeleteRenderbuffers(1, &m_depthRbo);
    if (m_msColor) glDeleteRenderbuffers(1, &m_msColor);
    if (m_msDepth) glDeleteRenderbuffers(1, &m_msDepth);
    if (m_albedoTex) glDeleteTextures(1, &m_albedoTex);
    if (m_normalTex) glDeleteTextures(1, &m_normalTex);
    if (m_msAlbedo) glDeleteRenderbuffers(1, &m_msAlbedo);
    if (m_msNormal) glDeleteRenderbuffers(1, &m_msNormal);
    m_albedoTex = m_normalTex = m_msAlbedo = m_msNormal = 0;
    if (s_boundTarget == this) s_boundTarget = nullptr;
    if (m_msFbo) glDeleteFramebuffers(1, &m_msFbo);
    if (m_fbo) glDeleteFramebuffers(1, &m_fbo);
    m_colorTex = m_depthTex = m_depthRbo = m_fbo = 0;
    m_msColor = m_msDepth = m_msFbo = 0;
}

void GLRenderTarget::Bind() const {
    // При MSAA рисуем в многосэмпловый буфер: именно там растеризатор считает
    // покрытие пикселя. Обычные текстуры — только приёмник Resolve.
    glBindFramebuffer(GL_FRAMEBUFFER, m_samples > 1 && m_msFbo ? m_msFbo : m_fbo);
    glViewport(0, 0, m_width, m_height);
    // Запись G-буфера выключена при каждой привязке: включает её только
    // освещаемый проход (GraphicsDevice::SetGBufferWrites).
    if (m_gbuffer) glDrawBuffers(1, kOnlyColor);
    s_boundTarget = m_gbuffer ? this : nullptr;
}

void GLRenderTarget::Resize(int width, int height) {
    if (width <= 0 || height <= 0) return;
    if (width == m_width && height == m_height) return;
    m_width = width;
    m_height = height;

    // Перевыделяем только хранилища вложений — FBO и параметры сохраняются.
    if (m_kind == RenderTargetKind::ColorHDRWithDepth || m_kind == RenderTargetKind::ColorHDR) {
        glBindTexture(GL_TEXTURE_2D, m_colorTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, width, height, 0, GL_RGBA, GL_FLOAT, nullptr);
        if (m_depthTex) {
            glBindTexture(GL_TEXTURE_2D, m_depthTex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, width, height, 0,
                         GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
        }
        for (unsigned int t : {m_albedoTex, m_normalTex}) {
            if (!t) continue;
            glBindTexture(GL_TEXTURE_2D, t);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        }
    } else {
        glBindTexture(GL_TEXTURE_2D, m_depthTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, width, height, 0,
                     GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
    }

    // Многосэмпловые вложения перевыделяются тем же размером — иначе blit при
    // разных размерах источника и приёмника молча ничего не переносит, и кадр
    // после смены размера окна остаётся пустым.
    if (m_samples > 1 && m_msFbo) {
        glBindRenderbuffer(GL_RENDERBUFFER, m_msColor);
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, m_samples, GL_RGBA16F, width, height);
        glBindRenderbuffer(GL_RENDERBUFFER, m_msDepth);
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, m_samples, GL_DEPTH_COMPONENT24,
                                         width, height);
        for (unsigned int rb : {m_msAlbedo, m_msNormal}) {
            if (!rb) continue;
            glBindRenderbuffer(GL_RENDERBUFFER, rb);
            glRenderbufferStorageMultisample(GL_RENDERBUFFER, m_samples, GL_RGBA8, width, height);
        }
    }
}

} // namespace sage::rhi
