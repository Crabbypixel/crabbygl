// Shader: loads one .glsl file holding both stages, compiles and links it, and sets uniforms
// by name through a cached location lookup.
#pragma once
#include "rendering/GL.h"
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <string>
#include <fstream>
#include <sstream>
#include <string_view>
#include <unordered_map>
#include <functional>
#include <cstddef>

class Shader
{
public:
	Shader() = default;
	~Shader();

	// Non-copyable, non-movable.
	Shader(const Shader&) = delete;
	Shader(Shader&&) = delete;
	Shader& operator=(const Shader&) = delete;
	Shader& operator=(Shader&&) = delete;

	void Load(const std::string& shaderPath);

	void Use() const noexcept;

	[[nodiscard]]
	unsigned int GetID() const noexcept { return m_id; }

	void SetBool(std::string_view name, bool value) noexcept;
	void SetInt(std::string_view name, int value) noexcept;
	void SetFloat(std::string_view name, float value) noexcept;
	void SetMat4(std::string_view name, const glm::mat4 & mat) noexcept;
	void SetVec3(std::string_view name, float f1, float f2, float f3) noexcept;
	void SetVec3(std::string_view name, const glm::vec3 & vec) noexcept;
	void SetIvec3(std::string_view name, const glm::ivec3 & ivec) noexcept;
	void SetIvec3(std::string_view name, int i1, int i2, int i3) noexcept;
	void SetVec2(std::string_view name, float f1, float f2) noexcept;
	void SetVec2(std::string_view name, const glm::vec2 & vec) noexcept;
	void SetIvec2(std::string_view name, const glm::ivec2 & ivec) noexcept;
	void SetIvec2(std::string_view name, int i1, int i2) noexcept;
	void SetVec4(std::string_view name, const glm::vec4 & vec) noexcept;
	void SetVec4(std::string_view name, float f1, float f2, float f3, float f4) noexcept;
	void SetIvec4(std::string_view name, const glm::ivec4 & vec) noexcept;
	void SetIvec4(std::string_view name, int f1, int f2, int f3, int f4) noexcept;

private:
	// Transparent hash (is_transparent + std::equal_to<>): find() takes the string_view as is,
	// no std::string built per lookup (C++20 heterogeneous lookup).
	struct StringHash
	{
		using is_transparent = void;
		std::size_t operator()(std::string_view s) const noexcept { return std::hash<std::string_view>{}(s); }
	};

	unsigned int m_id = 0;
	std::unordered_map<std::string, int, StringHash, std::equal_to<>> m_uniformLocationCache;

	// Cached; warns once per missing name, on the first lookup (not every frame).
	int GetUniformLocation(std::string_view name) noexcept;
	unsigned int CompileShader(unsigned int type, const std::string& source, const std::string& shaderPath);
};