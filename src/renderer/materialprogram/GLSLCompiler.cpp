// Copyright (C) 2026 DarkMatter Productions
#include "GLSLCompiler.h"

#include <cctype>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <utility>
#include <glslang/Public/ShaderLang.h>
#include <glslang/Public/ResourceLimits.h>
#include <glslang/Include/Types.h>
#include <SPIRV/GlslangToSpv.h>

namespace oq4material {
namespace {

constexpr EShMessages VulkanMessages = EShMessages(EShMsgSpvRules | EShMsgVulkanRules);
const char *UniformDeclaration = R"(
layout(set=0, binding=0, std140) uniform OQ4MaterialUniforms {
    vec4 parameters[32];
    mat4 modelView;
    mat4 projection;
    mat4 textureMatrix[8];
    vec4 stageColor;
    vec4 controls;
    mat4 modelViewProjection;
    mat4 modelViewProjectionVulkan;
    vec4 textureOrientation;
} oq4;
)";
const char *UniformDeclarationWithArrays = R"(
layout(set=0, binding=0, std140) uniform OQ4MaterialUniforms {
    vec4 parameters[32];
    mat4 modelView;
    mat4 projection;
    mat4 textureMatrix[8];
    vec4 stageColor;
    vec4 controls;
    mat4 modelViewProjection;
    mat4 modelViewProjectionVulkan;
    vec4 textureOrientation;
    vec4 arrayParameters[128];
} oq4;
)";

// Authored coordinates follow OpenGL's bottom-up rows. Images that Vulkan
// rendered keep top-down rows, so their 2D lookups flip Y (and the Y
// gradients) per texture slot. Bias forms only exist in fragment shaders.
const char *FlipHelpers = R"(
bool oq4Flipped(int b) { return b >= 0 && (uint(oq4.textureOrientation.x) & (1u << uint(b))) != 0u; }
vec2 oq4FlipY(int b, vec2 c) { return oq4Flipped(b) ? vec2(c.x, 1.0 - c.y) : c; }
vec3 oq4FlipYProj(int b, vec3 c) { return oq4Flipped(b) ? vec3(c.x, c.z - c.y, c.z) : c; }
vec4 oq4FlipYProj(int b, vec4 c) { return oq4Flipped(b) ? vec4(c.x, c.w - c.y, c.z, c.w) : c; }
vec2 oq4FlipD(int b, vec2 d) { return oq4Flipped(b) ? vec2(d.x, -d.y) : d; }
vec4 oq4FlipTexture2D(int b, sampler2D s, vec2 c) { return texture(s, oq4FlipY(b, c)); }
vec4 oq4FlipTexture2DProj(int b, sampler2D s, vec3 c) { return textureProj(s, oq4FlipYProj(b, c)); }
vec4 oq4FlipTexture2DProj(int b, sampler2D s, vec4 c) { return textureProj(s, oq4FlipYProj(b, c)); }
vec4 oq4FlipTexture2DLod(int b, sampler2D s, vec2 c, float l) { return textureLod(s, oq4FlipY(b, c), l); }
vec4 oq4FlipTexture2DProjLod(int b, sampler2D s, vec3 c, float l) { return textureProjLod(s, oq4FlipYProj(b, c), l); }
vec4 oq4FlipTexture2DProjLod(int b, sampler2D s, vec4 c, float l) { return textureProjLod(s, oq4FlipYProj(b, c), l); }
vec4 oq4FlipTexture2DGrad(int b, sampler2D s, vec2 c, vec2 x, vec2 y) { return textureGrad(s, oq4FlipY(b, c), oq4FlipD(b, x), oq4FlipD(b, y)); }
vec4 oq4FlipTexture2DProjGrad(int b, sampler2D s, vec3 c, vec2 x, vec2 y) { return textureProjGrad(s, oq4FlipYProj(b, c), oq4FlipD(b, x), oq4FlipD(b, y)); }
vec4 oq4FlipTexture2DProjGrad(int b, sampler2D s, vec4 c, vec2 x, vec2 y) { return textureProjGrad(s, oq4FlipYProj(b, c), oq4FlipD(b, x), oq4FlipD(b, y)); }
)";
const char *FlipBiasHelpers = R"(
vec4 oq4FlipTexture2D(int b, sampler2D s, vec2 c, float bias) { return texture(s, oq4FlipY(b, c), bias); }
vec4 oq4FlipTexture2DProj(int b, sampler2D s, vec3 c, float bias) { return textureProj(s, oq4FlipYProj(b, c), bias); }
vec4 oq4FlipTexture2DProj(int b, sampler2D s, vec4 c, float bias) { return textureProj(s, oq4FlipYProj(b, c), bias); }
)";

// The 2D lookups whose coordinates name a texture row.
const char *FlipFunction(const std::string &name) {
    static const std::map<std::string, const char *> functions = {
        {"texture2D", "oq4FlipTexture2D"}, {"texture2DProj", "oq4FlipTexture2DProj"},
        {"texture2DLod", "oq4FlipTexture2DLod"}, {"texture2DProjLod", "oq4FlipTexture2DProjLod"},
        {"texture2DGrad", "oq4FlipTexture2DGrad"}, {"texture2DProjGrad", "oq4FlipTexture2DProjGrad"},
        {"texture2DGradARB", "oq4FlipTexture2DGrad"}, {"texture2DProjGradARB", "oq4FlipTexture2DProjGrad"},
    };
    const auto found = functions.find(name);
    return found == functions.end() ? nullptr : found->second;
}

struct Process {
    bool initialized = glslang::InitializeProcess();
    std::mutex mutex;
    ~Process() { if (initialized) { glslang::FinalizeProcess(); } }
};

struct Token {
    std::string text;
    size_t begin;
    size_t end;
};

bool Identifier(const std::string &s) {
    if (s.empty() || (!std::isalpha(static_cast<unsigned char>(s[0])) && s[0] != '_')) { return false; }
    for (unsigned char c : s) { if (!std::isalnum(c) && c != '_') { return false; } }
    return s.rfind("gl_", 0) != 0 && s.rfind("oq4", 0) != 0;
}

// Token offsets preserve preprocessor #line records and diagnostic line numbers.
// Comments have already been removed by glslang, not by a regular expression.
std::vector<Token> Tokens(const std::string &source) {
    std::vector<Token> result;
    for (size_t i = 0; i < source.size();) {
        const unsigned char c = static_cast<unsigned char>(source[i]);
        if (std::isspace(c)) { ++i; continue; }
        const size_t begin = i++;
        if (c == '#') {
            while (i < source.size() && source[i] != '\n') { ++i; }
        } else if (std::isalnum(c) || c == '_') {
            while (i < source.size() && (std::isalnum(static_cast<unsigned char>(source[i])) || source[i] == '_')) { ++i; }
        }
        result.push_back({source.substr(begin, i - begin), begin, i});
    }
    return result;
}

bool Bindings(const std::vector<Binding> &bindings, int limit,
              std::map<std::string, int> &byName, std::string &error) {
    std::set<int> slots;
    for (const Binding &binding : bindings) {
        if (!Identifier(binding.name) || binding.slot < 0 || binding.slot >= limit ||
            binding.components < 0 || binding.components > 4 ||
            !byName.emplace(binding.name, binding.slot).second || !slots.insert(binding.slot).second) {
            error = "invalid or duplicate material binding '" + binding.name + "'";
            return false;
        }
    }
    return true;
}

// glslang retains the pointer arrays as well as their contents until parsing.
struct SourceShader : glslang::TShader {
    const char *text;
    const char *file;
    int length;
    SourceShader(EShLanguage stage, const std::string &source, const std::string &name)
        : glslang::TShader(stage), text(source.c_str()), file(name.c_str()), length(static_cast<int>(source.size())) {
        setStringsWithLengthsAndNames(&text, &length, &file, 1);
    }
};

std::unique_ptr<SourceShader> Shader(EShLanguage stage, const std::string &source, const std::string &name) {
    return std::make_unique<SourceShader>(stage, source, name);
}

bool Preprocess(EShLanguage stage, const std::string &source, const std::string &name,
                std::string &preprocessed, std::string &error) {
    auto shader = Shader(stage, source, name);
    glslang::TShader::ForbidIncluder includer;
    if (!shader->preprocess(GetDefaultResources(), 110, ENoProfile, false, false,
                            EShMsgDefault, &preprocessed, includer)) {
        error = name + ": preprocessing failed\n" + shader->getInfoLog();
        return false;
    }
    return true;
}

struct Rewrite {
    std::string source;
    std::string initialization;
    std::map<std::string, std::string> samplers;
    uint32_t arrayParameterMask = 0;
    bool flips = false;
};

int AttributeLocation(const std::string &name) {
    // These are the names bound explicitly by the OpenGL material linker.
    static const char *names[] = {"attr_Position", "", "attr_Normal", "attr_Tangent", "attr_Bitangent", "attr_TexCoord0"};
    for (int i = 0; i < 6; ++i) { if (name == names[i]) { return i; } }
    return -1;
}

std::string Builtin(const std::string &name, bool vertex) {
    static const std::map<std::string, std::string> common = {
        {"gl_ModelViewProjectionMatrix", "oq4.modelViewProjection"},
        {"gl_ModelViewProjectionMatrixInverse", "inverse(oq4.modelViewProjection)"},
        {"gl_ModelViewProjectionMatrixTranspose", "transpose(oq4.modelViewProjection)"},
        {"gl_ModelViewProjectionMatrixInverseTranspose", "transpose(inverse(oq4.modelViewProjection))"},
        {"gl_ModelViewMatrix", "oq4.modelView"},
        {"gl_ModelViewMatrixInverse", "inverse(oq4.modelView)"},
        {"gl_ModelViewMatrixTranspose", "transpose(oq4.modelView)"},
        {"gl_ModelViewMatrixInverseTranspose", "transpose(inverse(oq4.modelView))"},
        {"gl_ProjectionMatrix", "oq4.projection"},
        {"gl_ProjectionMatrixInverse", "inverse(oq4.projection)"},
        {"gl_ProjectionMatrixTranspose", "transpose(oq4.projection)"},
        {"gl_ProjectionMatrixInverseTranspose", "transpose(inverse(oq4.projection))"},
        {"gl_TextureMatrix", "oq4.textureMatrix"},
        {"gl_NormalMatrix", "transpose(inverse(mat3(oq4.modelView)))"},
        {"gl_TexCoord", "oq4TexCoord"},
        {"gl_FrontColor", "oq4FrontColor"},
        {"gl_BackColor", "oq4BackColor"},
        {"texture2D", "texture"}, {"textureCube", "texture"},
        {"texture2DProj", "textureProj"},
        {"texture2DLod", "textureLod"}, {"textureCubeLod", "textureLod"},
        {"texture2DProjLod", "textureProjLod"},
        {"texture2DGrad", "textureGrad"}, {"textureCubeGrad", "textureGrad"},
        {"texture2DProjGrad", "textureProjGrad"},
        {"texture2DGradARB", "textureGrad"}, {"textureCubeGradARB", "textureGrad"},
        {"texture2DProjGradARB", "textureProjGrad"},
        // Volumes (GLSL 1.10) and arrays (EXT_texture_array)
        {"texture3D", "texture"}, {"texture3DLod", "textureLod"},
        {"texture2DArray", "texture"}, {"texture2DArrayLod", "textureLod"},
        {"dFdy", "oq4DfdY"},
        {"ftransform", "oq4Transform"}, {"main", "oq4AuthoredMain"},
    };
    auto found = common.find(name);
    if (found != common.end()) { return found->second; }
    if (name == "gl_Color") { return vertex ? "oq4VertexColor()" : "(gl_FrontFacing ? oq4FrontColor : oq4BackColor)"; }
    if (vertex) {
        if (name == "gl_Vertex") { return "oq4Position"; }
        if (name == "gl_Normal") { return "oq4Normal.xyz"; }
        if (name == "gl_MultiTexCoord0") { return "oq4InputTexCoord"; }
        if (name.size() == 17 && name.rfind("gl_MultiTexCoord", 0) == 0 && name[16] >= '1' && name[16] <= '7') {
            return "vec4(0.0, 0.0, 0.0, 1.0)";
        }
    } else {
        if (name == "gl_FragColor") { return "oq4FragColor"; }
        if (name == "gl_FragCoord") { return "vec4(gl_FragCoord.x, oq4LowerOrigin ? gl_FragCoord.y : oq4.controls.w - gl_FragCoord.y, gl_FragCoord.zw)"; }
    }
    return name;
}

bool IsPrecisionQualifier(const std::string &text) {
    return text == "highp" || text == "mediump" || text == "lowp";
}

bool IsParamQualifier(const std::string &text) {
    return text == "in" || text == "out" || text == "inout" || text == "const" || IsPrecisionQualifier(text);
}

bool IsControlKeyword(const std::string &text) {
    return text == "if" || text == "for" || text == "while" || text == "switch" || text == "return"
        || text == "struct" || text == "uniform" || text == "attribute" || text == "varying" || text == "main";
}

struct SamplerHelperScan {
    // (funcName, paramCount) -> sorted 0-based indices of sampler2D params
    std::map<std::pair<std::string, int>, std::vector<int>> signatures;
    // Names of functions that have at least one sampler2D overload
    std::set<std::string> names;
    // Token indices of function-header names (excluded from call-site rewriting)
    std::set<size_t> headerNameTokens;
    // Token index where a parameter declaration starts -> text to insert before it ("int oq4FlipSlot_<p>, " or "int, ")
    std::map<size_t, std::string> paramInserts;
    // Token index of function body '{' -> map of sampler2D param name -> "oq4FlipSlot_<name>"
    std::map<size_t, std::map<std::string, std::string>> bodyParams;
};

SamplerHelperScan ScanSamplerHelpers(const std::vector<Token> &tokens) {
    struct Candidate {
        std::string funcName;
        int paramCount = 0;
        size_t headerToken = 0;
        size_t bodyBrace = 0;
        bool hasBody = false;
        std::vector<int> samplerIndices;
        std::map<size_t, std::string> localInserts;
        std::map<std::string, std::string> localBodyParams;
    };
    std::vector<Candidate> candidates;
    std::map<std::pair<std::string, int>, std::vector<int>> seen;
    std::set<std::pair<std::string, int>> ambiguous;
    int depth = 0;
    for (size_t i = 0; i < tokens.size(); ++i) {
        if (tokens[i].text == "{") { ++depth; continue; }
        if (tokens[i].text == "}") { --depth; continue; }
        if (depth != 0) { continue; }
        // Match top-level "<retType> <funcName> ( ... ) { or ;"
        if (i == 0 || i + 2 >= tokens.size()) { continue; }
        if (tokens[i + 1].text != "(") { continue; }
        const std::string &funcName = tokens[i].text;
        const std::string &prev = tokens[i - 1].text;
        if (!Identifier(funcName) || IsControlKeyword(funcName)) { continue; }
        if (prev == ";" || prev == "{" || prev == "}" || prev == "(" || prev == "," || prev == ")" || prev[0] == '#') { continue; }
        // Find matching ')'
        int pdepth = 1;
        size_t rparen = i + 2;
        while (rparen < tokens.size() && pdepth > 0) {
            if (tokens[rparen].text == "(") { ++pdepth; }
            else if (tokens[rparen].text == ")") { --pdepth; if (pdepth == 0) { break; } }
            ++rparen;
        }
        if (rparen >= tokens.size() || rparen + 1 >= tokens.size()) { continue; }
        const std::string &after = tokens[rparen + 1].text;
        if (after != "{" && after != ";") { continue; }
        // Split parameter list into comma-separated segments
        std::vector<std::pair<size_t, size_t>> params;
        if (rparen > i + 2) {
            size_t segStart = i + 2;
            int nested = 0;
            for (size_t k = i + 2; k < rparen; ++k) {
                const std::string &t = tokens[k].text;
                if (t == "(" || t == "[") { ++nested; }
                else if (t == ")" || t == "]") { --nested; }
                else if (t == "," && nested == 0) {
                    params.push_back({segStart, k});
                    segStart = k + 1;
                }
            }
            params.push_back({segStart, rparen});
        }
        Candidate cand;
        cand.funcName = funcName;
        cand.paramCount = static_cast<int>(params.size());
        cand.headerToken = i;
        cand.hasBody = (after == "{");
        cand.bodyBrace = rparen + 1;
        for (int p = 0; p < cand.paramCount; ++p) {
            size_t k = params[p].first;
            const size_t end = params[p].second;
            while (k < end && IsParamQualifier(tokens[k].text)) { ++k; }
            if (k < end && tokens[k].text == "sampler2D") {
                cand.samplerIndices.push_back(p);
                std::string pname;
                if (k + 1 < end && Identifier(tokens[k + 1].text)) {
                    pname = tokens[k + 1].text;
                }
                if (!pname.empty()) {
                    const std::string slotVar = "oq4FlipSlot_" + pname;
                    cand.localInserts[params[p].first] = "int " + slotVar + ", ";
                    cand.localBodyParams[pname] = slotVar;
                } else {
                    cand.localInserts[params[p].first] = "int, ";
                }
            }
        }
        const auto sigKey = std::make_pair(cand.funcName, cand.paramCount);
        auto existing = seen.find(sigKey);
        if (existing != seen.end() && existing->second != cand.samplerIndices) {
            ambiguous.insert(sigKey);
        } else {
            seen[sigKey] = cand.samplerIndices;
        }
        if (!cand.samplerIndices.empty()) {
            candidates.push_back(std::move(cand));
        }
    }
    SamplerHelperScan scan;
    for (auto &cand : candidates) {
        const auto sigKey = std::make_pair(cand.funcName, cand.paramCount);
        if (ambiguous.count(sigKey) != 0) { continue; }
        scan.signatures[sigKey] = cand.samplerIndices;
        scan.names.insert(cand.funcName);
        scan.headerNameTokens.insert(cand.headerToken);
        for (const auto &ins : cand.localInserts) { scan.paramInserts[ins.first] = ins.second; }
        if (cand.hasBody) { scan.bodyParams[cand.bodyBrace] = std::move(cand.localBodyParams); }
    }
    return scan;
}

bool ParsePositiveInt(const std::string &text, int &value) {
    if (text.empty()) { return false; }
    int parsed = 0;
    for (unsigned char c : text) {
        if (!std::isdigit(c)) { return false; }
        if (parsed > 100000) { return false; }
        parsed = parsed * 10 + (c - '0');
    }
    if (parsed <= 0) { return false; }
    value = parsed;
    return true;
}

bool Translate(const std::string &source, bool vertex, const std::map<std::string, int> &parameters,
               const std::map<std::string, int> &arrayParameters,
               const std::map<std::string, int> &textures, Rewrite &rewrite, std::string &error) {
    const auto tokens = Tokens(source);
    const SamplerHelperScan helpers = ScanSamplerHelpers(tokens);
    std::map<std::string, std::string> currentSamplerParams;
    std::map<size_t, std::string> callArgPrefix;
    std::map<size_t, std::string> tokenSuffix;
    size_t cursor = 0;
    int depth = 0;
    for (size_t i = 0; i < tokens.size(); ++i) {
        const Token &token = tokens[i];
        rewrite.source += source.substr(cursor, token.begin - cursor);
        cursor = token.end;
        const auto paramIns = helpers.paramInserts.find(i);
        if (paramIns != helpers.paramInserts.end()) {
            rewrite.source += paramIns->second;
        }
        const auto argIns = callArgPrefix.find(i);
        if (argIns != callArgPrefix.end()) {
            rewrite.source += argIns->second;
        }
        if (token.text.rfind("#version", 0) == 0) {
            // No silent reinterpretation of a newer language as compatibility GLSL.
            const std::string version = token.text.substr(8);
            if (version.find("110") == std::string::npos && version.find("120") == std::string::npos) {
                error = "only GLSL 1.10/1.20 material sources are supported";
                return false;
            }
            continue;
        }
        if (token.text.rfind("#extension", 0) == 0) {
            // Core 450 implements the explicit LOD/gradient operations and 2D
            // texture arrays (sampler2DArray in GLSL 1.20).
            if (token.text.find("GL_ARB_shader_texture_lod") == std::string::npos
                && token.text.find("GL_EXT_texture_array") == std::string::npos) {
                error = "unsupported material extension: " + token.text;
                return false;
            }
            continue;
        }
        if (token.text.rfind("oq4", 0) == 0) { error = "reserved compiler identifier: " + token.text; return false; }
        // Optional leading centroid/invariant qualifiers before varying at file scope.
        std::string varyingQualifiers;
        size_t qualIdx = i;
        if (depth == 0) {
            while (qualIdx < tokens.size() && (tokens[qualIdx].text == "centroid" || tokens[qualIdx].text == "invariant")) {
                varyingQualifiers += tokens[qualIdx].text + " ";
                ++qualIdx;
            }
        }
        const bool isVaryingWithPrefix = !varyingQualifiers.empty() && qualIdx < tokens.size() && tokens[qualIdx].text == "varying";
        if (depth == 0 && (isVaryingWithPrefix || token.text == "uniform" || token.text == "attribute" || token.text == "varying")) {
            const size_t startTokenBegin = token.begin;
            if (isVaryingWithPrefix) { i = qualIdx; }
            const std::string qualifier = tokens[i].text;
            if (++i >= tokens.size()) { error = "incomplete interface declaration"; return false; }
            if (IsPrecisionQualifier(tokens[i].text)) {
                if (++i >= tokens.size()) { error = "incomplete interface declaration"; return false; }
            }
            const std::string type = tokens[i].text;
            std::string replacement;
            for (;;) {
                if (++i >= tokens.size() || !Identifier(tokens[i].text)) { error = "invalid interface name"; return false; }
                const std::string name = tokens[i].text;
                if (qualifier == "uniform") {
                    if (type == "sampler2D" || type == "samplerCube" || type == "sampler3D" || type == "sampler2DArray") {
                        const auto binding = textures.find(name);
                        if (binding == textures.end()) { error = "sampler has no shaderTexture binding: " + name; return false; }
                        rewrite.samplers[name] = type;
                        replacement += "layout(set=1, binding=" + std::to_string(binding->second) + ") uniform " + type + " " + name + ";";
                    } else {
                        const auto arrayBinding = arrayParameters.find(name);
                        if (i + 1 < tokens.size() && tokens[i + 1].text == "[" && arrayBinding != arrayParameters.end()) {
                            if (type != "vec4") { error = "unsupported array shaderParm type '" + type + "' for " + name; return false; }
                            int count = 0;
                            if (i + 3 >= tokens.size() || !ParsePositiveInt(tokens[i + 2].text, count)
                                || tokens[i + 3].text != "]" || count > MaxArrayElements) {
                                error = "unsupported array size for shaderParm " + name;
                                return false;
                            }
                            i += 3;
                            const int baseIndex = arrayBinding->second * MaxArrayElements;
                            rewrite.arrayParameterMask |= 1u << arrayBinding->second;
                            replacement += "vec4 " + name + "[" + std::to_string(count) + "];";
                            rewrite.initialization += "for (int oq4Idx = 0; oq4Idx < " + std::to_string(count)
                                + "; ++oq4Idx) { " + name + "[oq4Idx] = oq4.arrayParameters["
                                + std::to_string(baseIndex) + " + oq4Idx]; }\n";
                        } else {
                            if (arrayBinding != arrayParameters.end()) {
                                error = "array shaderParm must be declared as a vec4 array: " + name;
                                return false;
                            }
                            const int width = type == "float" ? 1 : type == "vec2" ? 2 : type == "vec3" ? 3 : type == "vec4" ? 4 : 0;
                            if (!width) { error = "unsupported shaderParm type '" + type + "' for " + name; return false; }
                            replacement += type + " " + name + ";";
                            const auto binding = parameters.find(name);
                            const char *swizzles[] = {"", ".x", ".xy", ".xyz", ""};
                            const std::string value = binding == parameters.end() ? type + "(0.0)" :
                                "oq4.parameters[" + std::to_string(binding->second) + "]" + swizzles[width];
                            rewrite.initialization += name + " = " + value + ";\n";
                        }
                    }
                } else if (qualifier == "attribute") {
                    const int location = AttributeLocation(name);
                    if (!vertex || location < 0) { error = "unsupported vertex attribute: " + name; return false; }
                    const int width = type == "float" ? 1 : type == "vec2" ? 2 : type == "vec3" ? 3 : type == "vec4" ? 4 : 0;
                    if (!width) { error = "unsupported vertex attribute type: " + type; return false; }
                    const char *inputs[] = {"oq4Position", "oq4Color", "oq4Normal", "oq4Tangent", "oq4Bitangent", "oq4InputTexCoord"};
                    const char *swizzles[] = {"", ".x", ".xy", ".xyz", ""};
                    replacement += type + " " + name + ";";
                    rewrite.initialization += name + " = " + inputs[location] + swizzles[width] + ";\n";
                } else {
                    replacement += varyingQualifiers + std::string(vertex ? "out " : "in ") + type + " " + name + ";";
                }
                if (++i >= tokens.size()) { error = "unterminated interface declaration"; return false; }
                if (tokens[i].text == ";") { break; }
                if (tokens[i].text != ",") { error = "arrays or initializers are unsupported in material interface: " + name; return false; }
            }
            // Keep the original number of newlines for diagnostics after a rewrite.
            for (size_t p = startTokenBegin; p < tokens[i].end; ++p) { if (source[p] == '\n') { replacement += '\n'; } }
            rewrite.source += replacement;
            cursor = tokens[i].end;
            continue;
        }
        if (token.text == "{") {
            if (depth == 0) {
                const auto bodyIt = helpers.bodyParams.find(i);
                if (bodyIt != helpers.bodyParams.end()) {
                    currentSamplerParams = bodyIt->second;
                } else {
                    currentSamplerParams.clear();
                }
            }
            ++depth;
        }
        if (token.text == "}") {
            --depth;
            if (depth == 0) { currentSamplerParams.clear(); }
        }
        // Indexed texture-matrix inverse/transpose built-ins:
        // gl_TextureMatrixInverse[idx] -> inverse(oq4.textureMatrix[idx])
        if ((token.text == "gl_TextureMatrixInverse" || token.text == "gl_TextureMatrixTranspose"
                || token.text == "gl_TextureMatrixInverseTranspose")
            && i + 1 < tokens.size() && tokens[i + 1].text == "[") {
            int bdepth = 1;
            size_t closeBracket = i + 2;
            while (closeBracket < tokens.size() && bdepth > 0) {
                if (tokens[closeBracket].text == "[") { ++bdepth; }
                else if (tokens[closeBracket].text == "]") { --bdepth; if (bdepth == 0) { break; } }
                ++closeBracket;
            }
            if (closeBracket < tokens.size()) {
                if (token.text == "gl_TextureMatrixInverse") {
                    rewrite.source += "inverse(oq4.textureMatrix";
                    tokenSuffix[closeBracket] += ")";
                } else if (token.text == "gl_TextureMatrixTranspose") {
                    rewrite.source += "transpose(oq4.textureMatrix";
                    tokenSuffix[closeBracket] += ")";
                } else {
                    rewrite.source += "transpose(inverse(oq4.textureMatrix";
                    tokenSuffix[closeBracket] += "))";
                }
                continue;
            }
        }
        // texture2D(Image, ...) on a declared 2D sampler or helper sampler2D
        // parameter becomes oq4FlipTexture2D(<slot>, Image, ...).
        const char *flip = FlipFunction(token.text);
        if (flip != nullptr && i + 2 < tokens.size() && tokens[i + 1].text == "(") {
            const std::string &argName = tokens[i + 2].text;
            const auto sampler = rewrite.samplers.find(argName);
            const auto binding = textures.find(argName);
            if (sampler != rewrite.samplers.end() && sampler->second == "sampler2D" && binding != textures.end()) {
                rewrite.source += flip;
                rewrite.source += source.substr(cursor, tokens[i + 1].begin - cursor);
                rewrite.source += "(" + std::to_string(binding->second) + ", ";
                cursor = tokens[i + 1].end;
                rewrite.flips = true;
                ++i;
                continue;
            }
            const auto paramSlot = currentSamplerParams.find(argName);
            if (paramSlot != currentSamplerParams.end()) {
                rewrite.source += flip;
                rewrite.source += source.substr(cursor, tokens[i + 1].begin - cursor);
                rewrite.source += "(" + paramSlot->second + ", ";
                cursor = tokens[i + 1].end;
                rewrite.flips = true;
                ++i;
                continue;
            }
        }
        // Propagate texture-slot flip identity into helper functions taking sampler2D parameters.
        if (depth > 0 && helpers.names.count(token.text) && !helpers.headerNameTokens.count(i)
            && i + 1 < tokens.size() && tokens[i + 1].text == "(") {
            int pdepth = 1;
            size_t rparen = i + 2;
            std::vector<std::pair<size_t, size_t>> args;
            size_t argStart = i + 2;
            while (rparen < tokens.size() && pdepth > 0) {
                const std::string &t = tokens[rparen].text;
                if (t == "(") { ++pdepth; }
                else if (t == ")") {
                    --pdepth;
                    if (pdepth == 0) {
                        if (rparen > argStart) { args.push_back({argStart, rparen}); }
                        break;
                    }
                } else if (t == "," && pdepth == 1) {
                    args.push_back({argStart, rparen});
                    argStart = rparen + 1;
                }
                ++rparen;
            }
            if (rparen < tokens.size()) {
                const auto sig = helpers.signatures.find({token.text, static_cast<int>(args.size())});
                if (sig != helpers.signatures.end()) {
                    for (int idx : sig->second) {
                        const auto &range = args[idx];
                        std::string slotExpr = "-1";
                        if (range.second == range.first + 1) {
                            const std::string &argName = tokens[range.first].text;
                            const auto sampler = rewrite.samplers.find(argName);
                            const auto binding = textures.find(argName);
                            const auto paramSlot = currentSamplerParams.find(argName);
                            if (sampler != rewrite.samplers.end() && sampler->second == "sampler2D" && binding != textures.end()) {
                                slotExpr = std::to_string(binding->second);
                            } else if (paramSlot != currentSamplerParams.end()) {
                                slotExpr = paramSlot->second;
                            }
                        }
                        callArgPrefix[range.first] = slotExpr + ", ";
                    }
                }
            }
        }
        rewrite.source += Builtin(token.text, vertex);
        const auto suf = tokenSuffix.find(i);
        if (suf != tokenSuffix.end()) {
            rewrite.source += suf->second;
        }
    }
    rewrite.source += source.substr(cursor);
    return true;
}

std::string Interface(bool vertex, const std::set<std::string> &builtins, bool hasArrays) {
    std::string result = "#version 450\n";
    result += hasArrays ? UniformDeclarationWithArrays : UniformDeclaration;
    const char *direction = vertex ? "out " : "in ";
    if (builtins.count("gl_TexCoord")) { result += std::string(direction) + "vec4 oq4TexCoord[8];\n"; }
    const bool colors = builtins.count("gl_Color") || builtins.count("gl_FrontColor") || builtins.count("gl_BackColor");
    if (colors) { result += std::string(direction) + "vec4 oq4FrontColor;\n" + direction + "vec4 oq4BackColor;\n"; }
    if (vertex) {
        if (builtins.count("gl_Vertex") || builtins.count("ftransform") || builtins.count("attr_Position") || builtins.count("gl_ModelViewProjectionMatrix")) { result += "layout(location=0) in vec4 oq4Position;\n"; }
        if (builtins.count("gl_Normal") || builtins.count("attr_Normal")) { result += "layout(location=2) in vec4 oq4Normal;\n"; }
        if (builtins.count("attr_Tangent")) { result += "layout(location=3) in vec4 oq4Tangent;\n"; }
        if (builtins.count("attr_Bitangent")) { result += "layout(location=4) in vec4 oq4Bitangent;\n"; }
        if (builtins.count("gl_MultiTexCoord0") || builtins.count("attr_TexCoord0")) { result += "layout(location=5) in vec4 oq4InputTexCoord;\n"; }
        if (colors) {
            result += R"(
layout(location=1) in vec4 oq4Color;
vec4 oq4VertexColor() {
    if (oq4.controls.x < 0.5) return oq4.stageColor;
    // draw_common's authored GLSL path exposes the color array directly.
    // Stage tint/inverse modulation only apply when the authored shader does it.
    return oq4Color;
}
)";
        }
        if (builtins.count("ftransform")) { result += "vec4 oq4Transform() { return oq4.modelViewProjection * oq4Position; }\n"; }
    } else {
        result += "layout(constant_id=15) const bool oq4LowerOrigin=false;\n";
        result += "layout(location=0) out vec4 oq4FragColor;\n";
        if (builtins.count("dFdy")) {
            // The executor uses a negative-height viewport. Authored GL window
            // Y points up, while Vulkan fragment coordinates point down.
            for (const char *type : {"float", "vec2", "vec3", "vec4"}) {
                result += std::string(type) + " oq4DfdY(" + type + " v) { return (oq4LowerOrigin ? 1.0 : -1.0)*dFdy(v); }\n";
            }
        }
    }
    return result;
}

std::string Wrap(const Rewrite &rewrite, bool vertex, const std::set<std::string> &builtins, bool hasArrays) {
    std::string result = Interface(vertex, builtins, hasArrays);
    if (rewrite.flips) {
        result += FlipHelpers;
        if (!vertex) { result += FlipBiasHelpers; }
    }
    result += "#line 1\n" + rewrite.source + "\nvoid main() {\n";
    result += rewrite.initialization;
    if (vertex) {
        if (builtins.count("gl_TexCoord")) { result += "for (int i=0; i<8; ++i) oq4TexCoord[i]=vec4(0.0);\n"; }
        if (builtins.count("gl_Color") || builtins.count("gl_FrontColor") || builtins.count("gl_BackColor")) {
            result += "oq4FrontColor=oq4VertexColor(); oq4BackColor=oq4FrontColor;\n";
        }
        result += "oq4AuthoredMain();\n";
        if (builtins.count("ftransform") || builtins.count("gl_ModelViewProjectionMatrix")) {
            // ftransform promises the fixed-function position used by the
            // depth fill. Converting its already-rounded Z after the vertex
            // shader differs from converting the CPU matrix before the draw,
            // which creates holes under EQUAL. Preserve the engine transform
            // only when the authored program left that position unchanged.
            // Displaced/custom positions still receive ordinary GL->VK Z.
            result += "if (all(equal(gl_Position, oq4.modelViewProjection * oq4Position))) {\n"
                      "gl_Position = oq4.modelViewProjectionVulkan * oq4Position;\n} else ";
        }
        // textureOrientation.y is 1 when the pipeline clips depth in OpenGL's
        // [-w, w] range (VK_EXT_depth_clip_control); the position is then final.
        result += "{ if (oq4.textureOrientation.y < 0.5) gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5; }\n";
    } else {
        result += R"(
oq4AuthoredMain();
if (oq4.controls.y > 0.5) {
    if (oq4.controls.y < 1.5 && oq4FragColor.a <= oq4.controls.z) discard;
    if (oq4.controls.y >= 1.5 && oq4.controls.y < 2.5 && oq4FragColor.a >= oq4.controls.z) discard;
    if (oq4.controls.y >= 2.5 && oq4.controls.y < 3.5 && oq4FragColor.a < oq4.controls.z) discard;
    if (oq4.controls.y >= 3.5 && oq4FragColor.a != oq4.controls.z) discard;
}
)";
    }
    return result + "}\n";
}

bool CompilePair(const std::string &vertex, const std::string &fragment, const CompileRequest &request,
                 bool spirv, CompileResult &result) {
    auto vs = Shader(EShLangVertex, vertex, request.vertexName);
    auto fs = Shader(EShLangFragment, fragment, request.fragmentName);
    for (auto *shader : {vs.get(), fs.get()}) {
        if (spirv) {
            shader->setEnvInput(glslang::EShSourceGlsl, shader == vs.get() ? EShLangVertex : EShLangFragment, glslang::EShClientVulkan, 450);
            shader->setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_1);
            shader->setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_3);
            shader->setAutoMapLocations(true);
        }
        if (!shader->parse(GetDefaultResources(), spirv ? 450 : 110, false, spirv ? VulkanMessages : EShMsgDefault)) {
            result.diagnostic = (shader == vs.get() ? request.vertexName : request.fragmentName) +
                (spirv ? ": Vulkan compilation failed\n" : ": authored GLSL compilation failed\n") + shader->getInfoLog();
            return false;
        }
    }
    glslang::TProgram program;
    program.addShader(vs.get());
    program.addShader(fs.get());
    if (!program.link(spirv ? VulkanMessages : EShMsgDefault) || (spirv && !program.mapIO())) {
        result.diagnostic = request.vertexName + " + " + request.fragmentName + ": link failed\n" + program.getInfoLog();
        return false;
    }
    if (!program.buildReflection()) { result.diagnostic = "could not reflect material interface"; return false; }
    if (!spirv) {
        for (int i = 0; i < program.getNumUniformVariables(); ++i) {
            const auto &uniform = program.getUniform(i);
            std::string baseName = uniform.name;
            const size_t bracket = baseName.find('[');
            if (bracket != std::string::npos) { baseName.erase(bracket); }
            for (const Binding &binding : request.parameters) {
                if (binding.name == baseName && binding.components != 0 &&
                    uniform.getType() != nullptr &&
                    (uniform.getType()->isArray() || uniform.getType()->getVectorSize() != binding.components)) {
                    result.diagnostic = "shaderParm component count mismatch: " + binding.name;
                    return false;
                }
            }
            for (const Binding &binding : request.arrayParameters) {
                if (binding.name == baseName && uniform.getType() != nullptr) {
                    const auto *type = uniform.getType();
                    const int outerSize = type->isArray() ? type->getOuterArraySize() : 0;
                    const bool multiDim = type->isArray() && type->getArraySizes() != nullptr
                        && type->getArraySizes()->getNumDims() != 1;
                    if (!type->isArray() || multiDim || type->getVectorSize() != 4 ||
                        outerSize < 1 || outerSize > MaxArrayElements) {
                        result.diagnostic = "array shaderParm type or size mismatch: " + binding.name;
                        return false;
                    }
                }
            }
        }
        return true;
    }
    static const char *inputNames[] = {"oq4Position", "oq4Color", "oq4Normal", "oq4Tangent", "oq4Bitangent", "oq4InputTexCoord"};
    for (int i = 0; i < program.getNumPipeInputs(); ++i) {
        const auto &input = program.getPipeInput(i);
        bool found = false;
        for (int location = 0; location < 6; ++location) {
            if (input.name == inputNames[location]) { result.vertexInputMask |= 1u << location; found = true; break; }
        }
        if (!found) { result.diagnostic = "unsupported reflected vertex input: " + input.name; return false; }
    }
    glslang::TIntermediate *vsIntermediate = program.getIntermediate(EShLangVertex);
    glslang::TIntermediate *fsIntermediate = program.getIntermediate(EShLangFragment);
    if (vsIntermediate == nullptr || fsIntermediate == nullptr) {
        result.diagnostic = "SPIR-V generation failed: missing linked shader intermediate";
        return false;
    }
    glslang::SpvOptions options;
    options.disableOptimizer = true;
    options.validate = false; // SPIRV-Tools is not a runtime dependency.
    spv::SpvBuildLogger logger;
    glslang::GlslangToSpv(*vsIntermediate, result.vertex, &logger, &options);
    glslang::GlslangToSpv(*fsIntermediate, result.fragment, &logger, &options);
    if (result.vertex.size() < 5 || result.fragment.size() < 5 || !logger.getAllMessages().empty()) {
        result.diagnostic = "SPIR-V generation failed: " + logger.getAllMessages();
        result.vertex.clear();
        result.fragment.clear();
        return false;
    }
    return true;
}

} // namespace

bool CompileGLSL(const CompileRequest &request, CompileResult &result) {
    result = {};
    for (const std::string *source : {&request.vertexSource, &request.fragmentSource}) {
        if (source->empty() || source->size() > MaxSourceBytes || source->find('\0') != std::string::npos) {
            result.diagnostic = "empty, oversized or embedded-NUL material source";
            return false;
        }
    }
    std::map<std::string, int> parameters, arrayParameters, textures;
    if (!Bindings(request.parameters, MaxParameters, parameters, result.diagnostic) ||
        !Bindings(request.arrayParameters, MaxArrayParameters, arrayParameters, result.diagnostic) ||
        !Bindings(request.textures, MaxTextures, textures, result.diagnostic)) { return false; }
    for (const auto &parameter : parameters) {
        if (textures.count(parameter.first) || arrayParameters.count(parameter.first)) {
            result.diagnostic = "shaderParm/shaderTexture name collision: " + parameter.first;
            return false;
        }
    }
    for (const auto &arrayParam : arrayParameters) {
        if (textures.count(arrayParam.first)) {
            result.diagnostic = "shaderParm/shaderTexture name collision: " + arrayParam.first;
            return false;
        }
    }
    static Process process;
    std::lock_guard<std::mutex> lock(process.mutex);
    if (!process.initialized) { result.diagnostic = "glslang process initialization failed"; return false; }
    // Validate the original language before making uniforms writable globals.
    // Otherwise, illegal writes to an authored uniform could become valid code.
    if (!CompilePair(request.vertexSource, request.fragmentSource, request, false, result)) { return false; }
    std::string vertex, fragment;
    if (!Preprocess(EShLangVertex, request.vertexSource, request.vertexName, vertex, result.diagnostic) ||
        !Preprocess(EShLangFragment, request.fragmentSource, request.fragmentName, fragment, result.diagnostic)) { return false; }
    std::set<std::string> builtins;
    for (const auto *source : {&vertex, &fragment}) {
        for (const Token &token : Tokens(*source)) { builtins.insert(token.text); }
    }
    Rewrite vs, fs;
    if (!Translate(vertex, true, parameters, arrayParameters, textures, vs, result.diagnostic)) {
        result.diagnostic = request.vertexName + ": " + result.diagnostic;
        return false;
    }
    if (!Translate(fragment, false, parameters, arrayParameters, textures, fs, result.diagnostic)) {
        result.diagnostic = request.fragmentName + ": " + result.diagnostic;
        return false;
    }
    result.arrayParameterMask = vs.arrayParameterMask | fs.arrayParameterMask;
    const bool hasArrays = result.arrayParameterMask != 0;
    std::map<std::string, std::string> samplers = vs.samplers;
    samplers.insert(fs.samplers.begin(), fs.samplers.end());
    for (const auto &sampler : samplers) {
        const uint32_t bit = 1u << textures.at(sampler.first);
        result.textureMask |= bit;
        if (sampler.second == "samplerCube") { result.cubeTextureMask |= bit; }
        if (sampler.second == "sampler3D") { result.volumeTextureMask |= bit; }
        if (sampler.second == "sampler2DArray") { result.arrayTextureMask |= bit; }
    }
    result.vertexSource = Wrap(vs, true, builtins, hasArrays);
    result.fragmentSource = Wrap(fs, false, builtins, hasArrays);
    return CompilePair(result.vertexSource, result.fragmentSource, request, true, result);
}

} // namespace oq4material
