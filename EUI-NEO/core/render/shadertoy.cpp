#include "core/render/shadertoy.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string_view>
#include <unordered_set>

namespace core::render {
namespace {

constexpr const char* kReservedUniforms[] = {
    "iResolution", "iTime", "iTimeDelta", "iFrame", "iFrameRate", "iDate", "iMouse",
    "iChannel0", "iChannel1", "iChannel2", "iChannel3", "iChannelTime",
    "iChannelResolution", "iSampleRate"
};

bool validIdentifier(const std::string& value) {
    if (value.empty() ||
        (std::isalpha(static_cast<unsigned char>(value.front())) == 0 && value.front() != '_')) {
        return false;
    }
    return std::all_of(value.begin() + 1, value.end(), [](unsigned char ch) {
        return std::isalnum(ch) != 0 || ch == '_';
    });
}

void hashBytes(std::uint64_t& hash, const void* data, std::size_t size) {
    const auto* bytes = static_cast<const unsigned char*>(data);
    for (std::size_t i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ull;
    }
}

void hashString(std::uint64_t& hash, const std::string& value) {
    hashBytes(hash, value.data(), value.size());
    constexpr unsigned char delimiter = 0xffu;
    hashBytes(hash, &delimiter, 1);
}

template <typename T>
void hashValue(std::uint64_t& hash, const T& value) {
    hashBytes(hash, &value, sizeof(value));
}

void setUniform(ShaderToyGraph& graph,
                std::string name,
                ShaderToyUniformKind kind,
                std::array<float, 4> values) {
    const auto found = std::find_if(graph.uniforms.begin(), graph.uniforms.end(),
        [&](const ShaderToyUniform& uniform) { return uniform.name == name; });
    if (found == graph.uniforms.end()) {
        graph.uniforms.push_back({std::move(name), kind, values});
    } else {
        found->kind = kind;
        found->values = values;
    }
}

const char* kOpenGLPrelude = R"GLSL(#version 330 core
out vec4 euiFragColor;
in vec2 euiTexCoord;
uniform vec3 iResolution;
uniform float iTime;
uniform float iTimeDelta;
uniform int iFrame;
uniform float iFrameRate;
uniform vec4 iDate;
uniform vec4 iMouse;
uniform float iChannelTime[4];
uniform vec3 iChannelResolution[4];
uniform float iSampleRate;
uniform sampler2D iChannel0;
uniform sampler2D iChannel1;
uniform sampler2D iChannel2;
uniform sampler2D iChannel3;
)GLSL";

const char* kOpenGLPostlude = R"GLSL(
void main() {
    vec2 fragCoord = euiTexCoord * iResolution.xy;
    mainImage(euiFragColor, fragCoord);
}
)GLSL";

const char* uniformTypeName(ShaderToyUniformKind kind) {
    switch (kind) {
    case ShaderToyUniformKind::Float: return "float";
    case ShaderToyUniformKind::Vec2: return "vec2";
    case ShaderToyUniformKind::Vec3: return "vec3";
    case ShaderToyUniformKind::Vec4: return "vec4";
    case ShaderToyUniformKind::Int: return "int";
    }
    return "float";
}

std::string customUniformDeclarations(const std::vector<ShaderToyUniform>& uniforms) {
    std::string declarations;
    for (const ShaderToyUniform& uniform : uniforms) {
        declarations += "uniform ";
        declarations += uniformTypeName(uniform.kind);
        declarations += " ";
        declarations += uniform.name;
        declarations += ";\n";
    }
    return declarations;
}

} // namespace

ShaderToyChannel ShaderToyChannel::none() { return {}; }
ShaderToyChannel ShaderToyChannel::image(std::string path) {
    ShaderToyChannel result;
    result.kind = ShaderToyChannelKind::Image;
    result.source = std::move(path);
    return result;
}
ShaderToyChannel ShaderToyChannel::buffer(std::string passName) {
    ShaderToyChannel result;
    result.kind = ShaderToyChannelKind::Buffer;
    result.source = std::move(passName);
    return result;
}
ShaderToyChannel ShaderToyChannel::self() {
    ShaderToyChannel result;
    result.kind = ShaderToyChannelKind::Self;
    return result;
}
ShaderToyPass& ShaderToyGraph::addPass(std::string name,
                                      std::string fragmentPath,
                                      std::string spirvPath) {
    if (spirvPath.empty()) {
        spirvPath = shaderToyDefaultSpirvPath(fragmentPath);
    }
    ShaderToyPass pass;
    pass.name = std::move(name);
    pass.fragmentPath = std::move(fragmentPath);
    pass.spirvPath = std::move(spirvPath);
    passes.push_back(std::move(pass));
    return passes.back();
}

ShaderToyPass& ShaderToyGraph::addInlinePass(std::string name,
                                            std::string fragmentSource,
                                            std::string spirvPath,
                                            std::string sourceName) {
    ShaderToyPass pass;
    pass.name = std::move(name);
    pass.sourceKind = ShaderToySourceKind::Inline;
    pass.fragmentPath = sourceName.empty()
        ? std::string("<inline:") + pass.name + ">"
        : std::move(sourceName);
    pass.fragmentSource = std::move(fragmentSource);
    pass.spirvPath = std::move(spirvPath);
    passes.push_back(std::move(pass));
    return passes.back();
}

ShaderToyGraph& ShaderToyGraph::setChannel(const std::string& passName,
                                           std::size_t channel,
                                           ShaderToyChannel input) {
    if (channel < kShaderToyChannelCount) {
        if (ShaderToyPass* pass = findPass(passName)) {
            pass->channels[channel] = std::move(input);
        }
    }
    return *this;
}

ShaderToyGraph& ShaderToyGraph::setUniform(std::string name, float value) {
    ::core::render::setUniform(*this, std::move(name), ShaderToyUniformKind::Float,
                              {value, 0.0f, 0.0f, 0.0f});
    return *this;
}
ShaderToyGraph& ShaderToyGraph::setUniform(std::string name, const Vec2& value) {
    ::core::render::setUniform(*this, std::move(name), ShaderToyUniformKind::Vec2,
                              {value.x, value.y, 0.0f, 0.0f});
    return *this;
}
ShaderToyGraph& ShaderToyGraph::setUniform(std::string name, const Vec3& value) {
    ::core::render::setUniform(*this, std::move(name), ShaderToyUniformKind::Vec3,
                              {value.x, value.y, value.z, 0.0f});
    return *this;
}
ShaderToyGraph& ShaderToyGraph::setUniform(std::string name, const Color& value) {
    ::core::render::setUniform(*this, std::move(name), ShaderToyUniformKind::Vec4,
                              {value.r, value.g, value.b, value.a});
    return *this;
}
ShaderToyGraph& ShaderToyGraph::setUniform(std::string name, int value) {
    ::core::render::setUniform(*this, std::move(name), ShaderToyUniformKind::Int,
                              {static_cast<float>(value), 0.0f, 0.0f, 0.0f});
    return *this;
}

const ShaderToyPass* ShaderToyGraph::findPass(const std::string& name) const {
    const auto found = std::find_if(passes.begin(), passes.end(),
        [&](const ShaderToyPass& pass) { return pass.name == name; });
    return found == passes.end() ? nullptr : &*found;
}
ShaderToyPass* ShaderToyGraph::findPass(const std::string& name) {
    const auto found = std::find_if(passes.begin(), passes.end(),
        [&](const ShaderToyPass& pass) { return pass.name == name; });
    return found == passes.end() ? nullptr : &*found;
}

bool isShaderToyReservedUniform(const std::string& name) {
    return std::any_of(std::begin(kReservedUniforms), std::end(kReservedUniforms),
        [&](const char* reserved) { return name == reserved; });
}

ShaderToyValidationResult validateShaderToyGraph(const ShaderToyGraph& graph) {
    ShaderToyValidationResult result;
    if (graph.passes.empty()) {
        result.errors.push_back({ShaderToyErrorCode::EmptyGraph, {}, {}, {}, {}, 0,
                                 "A Shadertoy graph requires at least one pass."});
        return result;
    }

    std::unordered_set<std::string> passNames;
    for (const ShaderToyPass& pass : graph.passes) {
        if (pass.name.empty()) {
            result.errors.push_back({ShaderToyErrorCode::EmptyPassName, {}, {}, {}, pass.fragmentPath, 0,
                                     "Pass names must not be empty."});
        } else if (!passNames.insert(pass.name).second) {
            result.errors.push_back({ShaderToyErrorCode::DuplicatePassName, {}, pass.name, {}, pass.fragmentPath, 0,
                                     "Pass names must be unique."});
        }
        if (pass.sourceKind == ShaderToySourceKind::File &&
            pass.fragmentPath.empty()) {
            result.errors.push_back({ShaderToyErrorCode::MissingFragmentPath, {}, pass.name, "fragment", {}, 0,
                                     "A pass requires a fragment source path."});
        } else if (pass.sourceKind == ShaderToySourceKind::Inline &&
                   pass.fragmentSource.empty()) {
            result.errors.push_back({ShaderToyErrorCode::MissingFragmentPath, {}, pass.name, "fragment", pass.fragmentPath, 0,
                                     "An inline pass requires fragment source text."});
        }
    }

    for (const ShaderToyPass& pass : graph.passes) {
        for (const ShaderToyChannel& channel : pass.channels) {
            if (channel.kind == ShaderToyChannelKind::Image && channel.source.empty()) {
                result.errors.push_back({ShaderToyErrorCode::EmptyImagePath, {}, pass.name, {}, {}, 0,
                                         "An image channel requires a source path."});
            } else if (channel.kind == ShaderToyChannelKind::Buffer) {
                if (channel.source == pass.name) {
                    result.errors.push_back({ShaderToyErrorCode::BufferReferencesSelf, {}, pass.name, {}, {}, 0,
                                             "Use ShaderToyChannel::self() for feedback."});
                } else if (graph.findPass(channel.source) == nullptr) {
                    result.errors.push_back({ShaderToyErrorCode::MissingBufferPass, {}, pass.name, {}, {}, 0,
                                             "A buffer channel references an unknown pass: " + channel.source});
                }
            }
        }
    }

    std::unordered_set<std::string> uniformNames;
    if (graph.uniforms.size() > kShaderToyCustomUniformCount) {
        result.errors.push_back({ShaderToyErrorCode::TooManyUniforms, {}, {}, "uniform", {}, 0,
                                 "A Shadertoy graph supports at most 16 custom uniforms."});
    }
    for (const ShaderToyUniform& uniform : graph.uniforms) {
        ShaderToyErrorCode code = ShaderToyErrorCode::None;
        std::string message;
        if (!validIdentifier(uniform.name)) {
            code = ShaderToyErrorCode::InvalidUniformName;
            message = "Custom uniform names must be valid GLSL identifiers.";
        } else if (isShaderToyReservedUniform(uniform.name)) {
            code = ShaderToyErrorCode::ReservedUniformName;
            message = "Custom uniforms cannot replace Shadertoy built-ins.";
        } else if (!uniformNames.insert(uniform.name).second) {
            code = ShaderToyErrorCode::DuplicateUniformName;
            message = "Custom uniform names must be unique.";
        }
        if (code != ShaderToyErrorCode::None) {
            result.errors.push_back({code, {}, {}, "uniform", {}, 0, std::move(message)});
        }
    }
    return result;
}

std::uint64_t shaderToyGraphHash(const ShaderToyGraph& graph) {
    std::uint64_t hash = 1469598103934665603ull;
    for (const ShaderToyPass& pass : graph.passes) {
        hashString(hash, pass.name);
        hashValue(hash, pass.sourceKind);
        hashString(hash, pass.fragmentPath);
        hashString(hash, pass.fragmentSource);
        hashString(hash, pass.spirvPath);
        for (const ShaderToyChannel& channel : pass.channels) {
            hashValue(hash, channel.kind);
            hashString(hash, channel.source);
        }
    }
    for (const ShaderToyUniform& uniform : graph.uniforms) {
        hashString(hash, uniform.name);
        hashValue(hash, uniform.kind);
        hashBytes(hash, uniform.values.data(), uniform.values.size() * sizeof(float));
    }
    return hash;
}

std::uint64_t shaderToyResourceHash(const ShaderToyGraph& graph) {
    std::uint64_t hash = 1469598103934665603ull;
    for (const ShaderToyPass& pass : graph.passes) {
        hashString(hash, pass.name);
        hashValue(hash, pass.sourceKind);
        hashString(hash, pass.fragmentPath);
        hashString(hash, pass.fragmentSource);
        hashString(hash, pass.spirvPath);
        for (const ShaderToyChannel& channel : pass.channels) {
            hashValue(hash, channel.kind);
            hashString(hash, channel.source);
        }
    }
    for (const ShaderToyUniform& uniform : graph.uniforms) {
        hashString(hash, uniform.name);
        hashValue(hash, uniform.kind);
    }
    return hash;
}

std::uint64_t shaderToyErrorHash(const ShaderToyError& error) {
    if (!error) {
        return 0;
    }
    std::uint64_t hash = 1469598103934665603ull;
    hashValue(hash, error.code);
    hashString(hash, error.elementId);
    hashString(hash, error.passName);
    hashString(hash, error.stage);
    hashString(hash, error.sourcePath);
    hashValue(hash, error.line);
    hashString(hash, error.message);
    return hash;
}

std::string shaderToyDefaultSpirvPath(const std::string& fragmentPath) {
    return fragmentPath.empty() ? std::string{} : fragmentPath + ".spv";
}

bool loadShaderToySource(const std::string& path, std::string& source, ShaderToyError& error) {
    std::ifstream input(std::filesystem::u8path(path), std::ios::binary);
    if (!input) {
        error = {ShaderToyErrorCode::SourceReadFailed, {}, {}, "fragment", path, 0,
                 "Unable to read Shadertoy fragment source."};
        source.clear();
        return false;
    }
    std::ostringstream contents;
    contents << input.rdbuf();
    source = contents.str();
    error = {};
    return true;
}

bool resolveShaderToySource(const ShaderToyPass& pass,
                            std::string& source,
                            ShaderToyError& error) {
    if (pass.sourceKind == ShaderToySourceKind::Inline) {
        if (pass.fragmentSource.empty()) {
            source.clear();
            error = {ShaderToyErrorCode::SourceReadFailed, {}, pass.name,
                     "fragment", pass.fragmentPath, 0,
                     "Inline Shadertoy fragment source is empty."};
            return false;
        }
        source = pass.fragmentSource;
        error = {};
        return true;
    }
    if (!loadShaderToySource(pass.fragmentPath, source, error)) {
        error.passName = pass.name;
        return false;
    }
    return true;
}

std::string wrapShaderToyOpenGL(const std::string& source,
                                const std::vector<ShaderToyUniform>& uniforms) {
    return std::string(kOpenGLPrelude) + customUniformDeclarations(uniforms) +
           "#line 1\n" + source + kOpenGLPostlude;
}

} // namespace core::render
