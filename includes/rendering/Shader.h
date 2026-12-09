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

	// Non-copyable, non-movable
	Shader(const Shader&) = delete;
	Shader(Shader&&) = delete;
	Shader& operator=(const Shader&) = delete;
	Shader& operator=(Shader&&) = delete;

	void load(const std::string& shaderPath);

	void use() const noexcept;

	[[nodiscard]]
	unsigned int getID() const noexcept { return m_id; }

	void setBool(std::string_view name, bool value) noexcept;
	void setInt(std::string_view name, int value) noexcept;
	void setFloat(std::string_view name, float value) noexcept;
	void setMat4(std::string_view name, const glm::mat4 & mat) noexcept;
	void setVec3(std::string_view name, float f1, float f2, float f3) noexcept;
	void setVec3(std::string_view name, const glm::vec3 & vec) noexcept;
	void setIvec3(std::string_view name, const glm::ivec3 & ivec) noexcept;
	void setIvec3(std::string_view name, int i1, int i2, int i3) noexcept;
	void setVec2(std::string_view name, float f1, float f2) noexcept;
	void setVec2(std::string_view name, const glm::vec2 & vec) noexcept;
	void setIvec2(std::string_view name, const glm::ivec2 & ivec) noexcept;
	void setIvec2(std::string_view name, int i1, int i2) noexcept;
	void setVec4(std::string_view name, const glm::vec4 & vec) noexcept;
	void setVec4(std::string_view name, float f1, float f2, float f3, float f4) noexcept;
	void setIvec4(std::string_view name, const glm::ivec4 & vec) noexcept;
	void setIvec4(std::string_view name, int f1, int f2, int f3, int f4) noexcept;

private:
	// Transparent hash (is_transparent + std::equal_to<>): find() takes the string_view as is,
	// no std::string built per lookup (C++20 heterogeneous lookup)
	struct StringHash
	{
		using is_transparent = void;
		std::size_t operator()(std::string_view s) const noexcept { return std::hash<std::string_view>{}(s); }
	};

	unsigned int m_id = 0;
	std::unordered_map<std::string, int, StringHash, std::equal_to<>> m_uniformLocationCache;

	// Cached; warns once per missing name, on the first lookup (not every frame)
	int GetUniformLocation(std::string_view name) noexcept;
	unsigned int CompileShader(unsigned int type, const std::string& source, const std::string& shaderPath);
};