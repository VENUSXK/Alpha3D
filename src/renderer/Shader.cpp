#include "renderer/Shader.h"

#include <filesystem>
#include <unordered_set>

namespace {

std::string PreprocessShaderFile(
    const std::filesystem::path& filePath,
    const std::vector<std::string>& defines,
    std::unordered_set<std::string>& includedFiles,
    bool isRoot
) {
    std::ifstream file(filePath);
    if (!file.is_open()) {
        LOG_ERROR("Shader reading failed: {}", filePath.string());
        return "";
    }

    std::ostringstream output;
    std::string line;
    bool definesInjected = !isRoot || defines.empty();

    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();

        // Trim leading whitespace to inspect preprocessor directives
        const size_t firstNonSpace = line.find_first_not_of(" \t");
        if (firstNonSpace != std::string::npos && line.compare(firstNonSpace, 8, "#include") == 0) {
            const size_t firstQuote = line.find('"', firstNonSpace + 8);
            const size_t secondQuote = firstQuote != std::string::npos ? line.find('"', firstQuote + 1) : std::string::npos;
            if (firstQuote != std::string::npos && secondQuote != std::string::npos && secondQuote > firstQuote + 1) {
                const std::string includeRel = line.substr(firstQuote + 1, secondQuote - firstQuote - 1);
                std::filesystem::path resolved = (filePath.parent_path() / includeRel).lexically_normal();
                if (!std::filesystem::exists(resolved)) {
                    resolved = (std::filesystem::path("shaders") / includeRel).lexically_normal();
                }
                const std::string key = resolved.generic_string();
                if (includedFiles.insert(key).second) {
                    output << PreprocessShaderFile(resolved, defines, includedFiles, false) << '\n';
                }
                continue;
            }
        }

        output << line << '\n';

        if (!definesInjected && firstNonSpace != std::string::npos && line.compare(firstNonSpace, 8, "#version") == 0) {
            for (const std::string& symbol : defines) {
                output << "#define " << symbol << '\n';
            }
            definesInjected = true;
        }
    }

    if (isRoot) {
        LOG_INFO("Shader readed: {}.", filePath.string());
    }
    return output.str();
}

std::string ReadFromShader(const char* shaderPath, const std::vector<std::string>& defines) {
    std::unordered_set<std::string> includedFiles;
    const std::filesystem::path rootPath = std::filesystem::path(shaderPath).lexically_normal();
    includedFiles.insert(rootPath.generic_string());
    return PreprocessShaderFile(rootPath, defines, includedFiles, true);
}

} // namespace

unsigned int CompileShader(const char* shaderCode, const char* shaderpath, GLenum shaderType) {
    char infoLog[1024];
    int success;
    unsigned int shaderId = glCreateShader(shaderType);
    glShaderSource(shaderId, 1, &shaderCode, NULL);
    glCompileShader(shaderId);
    // compile error
    glGetShaderiv(shaderId, GL_COMPILE_STATUS, &success);
    if (!success)
    {
        glGetShaderInfoLog(shaderId, sizeof(infoLog), NULL, infoLog);
        LOG_ERROR("Shader compiled failed: {}. {}", shaderpath, infoLog);
    }
    else {
        LOG_INFO("Shader compiled: {}.", shaderpath);
    }
    return shaderId;
}

unsigned int LinkShader(unsigned int vertexShaderId, unsigned int fragmentShaderId, const char* vertexShaderPath, const char* fragmentShaderPath) {
    char infoLog[1024];
    int success;
    unsigned int programId = glCreateProgram();
    glAttachShader(programId, vertexShaderId);
    glAttachShader(programId, fragmentShaderId);
    glLinkProgram(programId);
    glGetProgramiv(programId, GL_LINK_STATUS, &success);
    if (!success)
    {
        glGetProgramInfoLog(programId, sizeof(infoLog), NULL, infoLog);
        LOG_ERROR("Shaders linking failed: {}, {}. {}", vertexShaderPath, fragmentShaderPath, infoLog);
    }
    else {
        LOG_INFO("Shader linked: {} and {}.", vertexShaderPath, fragmentShaderPath);
    }
    glDeleteShader(vertexShaderId);
    glDeleteShader(fragmentShaderId);
    return programId;
}

Shader::Shader(const char* vertexShaderPath, const char* fragmentShaderPath, const std::vector<std::string>& defines) {
    const std::string vertexSource = ReadFromShader(vertexShaderPath, defines);
    const std::string fragmentSource = ReadFromShader(fragmentShaderPath, defines);
    const unsigned int vertexShaderId = CompileShader(vertexSource.c_str(), vertexShaderPath, GL_VERTEX_SHADER);
    const unsigned int fragmentShaderId = CompileShader(fragmentSource.c_str(), fragmentShaderPath, GL_FRAGMENT_SHADER);
    ID = LinkShader(vertexShaderId, fragmentShaderId, vertexShaderPath, fragmentShaderPath);
}

void Shader::use()
{
    glUseProgram(ID);
}

