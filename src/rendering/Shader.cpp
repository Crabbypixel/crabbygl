#include "rendering/Shader.h"
#include "debug/Log.h"

#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>

#ifdef __EMSCRIPTEN__
static const std::string GLSL_HEADER = "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;\n";
#else
static const std::string GLSL_HEADER = "#version 330 core\n";
#endif

void Shader::Load(const std::string& shaderPath)
{
	std::ifstream stream(shaderPath);

	// A missing or broken shader renders the game unplayable: throw, RendererThread catches it once.
	if (!stream.is_open())
		throw std::runtime_error(std::format("Shader '{}' not found", shaderPath));

	// Each .glsl holds every stage in its own #ifdef SHADER_<STAGE> ... #endif block. Compile the whole
	// file once per stage with that macro defined, and let the GLSL preprocessor pick the block.
	const std::string source((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
	bool isGeometryShaderPresent = source.find("#ifdef SHADER_GEOMETRY") != std::string::npos;

	// #version must stay the first line, so the stage macro goes right after the header.
	const std::string vertexShader = GLSL_HEADER + "#define SHADER_VERTEX\n" + source;
	const std::string fragmentShader = GLSL_HEADER + "#define SHADER_FRAGMENT\n" + source;
	std::string geometryShader;

	if (isGeometryShaderPresent)
		geometryShader = GLSL_HEADER + "#define SHADER_GEOMETRY\n" + source;

	// Compile shaders
	unsigned int vs = CompileShader(GL_VERTEX_SHADER, vertexShader, shaderPath);
	unsigned int fs = CompileShader(GL_FRAGMENT_SHADER, fragmentShader, shaderPath);
	unsigned int gs = 0;

#ifdef __EMSCRIPTEN__
	// GLES 3.0 / WebGL2 has no geometry stage. No shader uses one today; fail loudly
	// if one is added instead of rendering garbage.
	if (isGeometryShaderPresent)
		throw std::runtime_error(std::format("Shader '{}': geometry shaders are unsupported on web", shaderPath));
#else
	if (isGeometryShaderPresent)
		gs = CompileShader(GL_GEOMETRY_SHADER, geometryShader, shaderPath);
#endif

	// Link shaders
	m_id = glCreateProgram();
	glAttachShader(m_id, vs);
	glAttachShader(m_id, fs);
	if (isGeometryShaderPresent)
		glAttachShader(m_id, gs);

	glLinkProgram(m_id);
	glValidateProgram(m_id);

	// Check for linking errors
	int result;
	glGetProgramiv(m_id, GL_LINK_STATUS, &result);

	if (!result)
	{
		int length;
		glGetProgramiv(m_id, GL_INFO_LOG_LENGTH, &length);

		std::string message(length, '\0');
		glGetProgramInfoLog(m_id, length, &length, message.data());

		glDeleteShader(vs);
		glDeleteShader(fs);

		if (isGeometryShaderPresent)
			glDeleteShader(gs);

		glDeleteProgram(m_id);
		m_id = 0;

		throw std::runtime_error(std::format("Shader '{}' failed to link:\n{}", shaderPath, message));
	}

	glDeleteShader(vs);
	glDeleteShader(fs);

	if (isGeometryShaderPresent)
		glDeleteShader(gs);
}

void Shader::Use() const noexcept
{
	glUseProgram(m_id);
}

void Shader::SetBool(std::string_view name, bool value) noexcept
{
	glUniform1i(GetUniformLocation(name), (int)value);
}

void Shader::SetInt(std::string_view name, int value) noexcept
{
	glUniform1i(GetUniformLocation(name), value);
}

void Shader::SetFloat(std::string_view name, float value) noexcept
{
	glUniform1f(GetUniformLocation(name), value);
}

void Shader::SetMat4(std::string_view name, const glm::mat4& mat) noexcept
{
	glUniformMatrix4fv(GetUniformLocation(name), 1, GL_FALSE, glm::value_ptr(mat));
}

void Shader::SetVec3(std::string_view name, float f1, float f2, float f3) noexcept
{
	glUniform3f(GetUniformLocation(name), f1, f2, f3);
}

void Shader::SetVec3(std::string_view name, const glm::vec3& vec) noexcept
{
	glUniform3f(GetUniformLocation(name), vec.x, vec.y, vec.z);
}

void Shader::SetIvec3(std::string_view name, const glm::ivec3& ivec) noexcept
{
	glUniform3i(GetUniformLocation(name), ivec.x, ivec.y, ivec.z);
}

void Shader::SetIvec3(std::string_view name, int i1, int i2, int i3) noexcept
{
	glUniform3i(GetUniformLocation(name), i1, i2, i3);
}

void Shader::SetVec4(std::string_view name, const glm::vec4& vec) noexcept
{
	glUniform4f(GetUniformLocation(name), vec.x, vec.y, vec.z, vec.w);
}

void Shader::SetVec4(std::string_view name, float f1, float f2, float f3, float f4) noexcept
{
	glUniform4f(GetUniformLocation(name), f1, f2, f3, f4);
}

void Shader::SetIvec4(std::string_view name, const glm::ivec4& vec) noexcept
{
	glUniform4i(GetUniformLocation(name), vec.x, vec.y, vec.z, vec.w);
}

void Shader::SetIvec4(std::string_view name, int i1, int i2, int i3, int i4) noexcept
{
	glUniform4i(GetUniformLocation(name), i1, i2, i3, i4);
}

void Shader::SetVec2(std::string_view name, float f1, float f2) noexcept
{
	glUniform2f(GetUniformLocation(name), f1, f2);
}

void Shader::SetVec2(std::string_view name, const glm::vec2& vec) noexcept
{
	glUniform2f(GetUniformLocation(name), vec.x, vec.y);
}

void Shader::SetIvec2(std::string_view name, const glm::ivec2& ivec) noexcept
{
	glUniform2i(GetUniformLocation(name), ivec.x, ivec.y);
}

void Shader::SetIvec2(std::string_view name, int i1, int i2) noexcept
{
	glUniform2i(GetUniformLocation(name), i1, i2);
}

// Private utility function - to get uniform location with caching.
int Shader::GetUniformLocation(std::string_view name) noexcept
{
	auto it = m_uniformLocationCache.find(name);

	if (it != m_uniformLocationCache.end())
		return it->second;

	// Miss: glGetUniformLocation needs a NUL-terminated string and a string_view isn't one.
	// Build the std::string here only, once per name; it becomes the cache key.
	std::string key(name);
	const int location = glGetUniformLocation(m_id, key.c_str());

	if (location == -1)
		Log::Warn("Shader uniform not found: {}", name);

	m_uniformLocationCache.emplace(std::move(key), location);
	return location;
}

// Compiles one shader stage (vertex, fragment or geometry).
unsigned int Shader::CompileShader(unsigned int type, const std::string& source, const std::string& shaderPath)
{
	unsigned int shader = glCreateShader(type);
	const char* shaderSource = source.c_str();
	glShaderSource(shader, 1, &shaderSource, nullptr);
	glCompileShader(shader);

	int result;
	glGetShaderiv(shader, GL_COMPILE_STATUS, &result);

	if (!result)
	{
		int length;
		glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);

		// Generate info log
		std::string message(length, '\0');
		glGetShaderInfoLog(shader, length, &length, message.data());

		glDeleteShader(shader);

		const char* stage = (type == GL_VERTEX_SHADER) ? "vertex" : (type == GL_FRAGMENT_SHADER) ? "fragment" : "geometry";
		throw std::runtime_error(std::format("Shader '{}': {} stage failed to compile:\n{}", shaderPath, stage, message));
	}

	return shader;
}

Shader::~Shader()
{
	if (m_id != 0)
		glDeleteProgram(m_id);
}