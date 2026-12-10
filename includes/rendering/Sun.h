// Sun: a camera-anchored disc and halo for the sun; a second instance with other colors draws the moon.
// Owns its shader and GL buffers.
#pragma once
#include "rendering/Shader.h"
#include <glm/glm.hpp>
#include <string>

class Sun
{
public:
	Sun() = default;
	~Sun();

	// Non-copyable and non-movable as it owns OpenGL resources.
	Sun(const Sun&) = delete;
	Sun(Sun&&) = delete;
	Sun& operator=(const Sun&) = delete;
	Sun& operator=(Sun&&) = delete;

	void Init(const std::string& shaderFile);
	void Draw(const glm::vec3& cameraPos, const glm::vec3& lightDir);
	
	float distance = 400.0f;	// distance from camera to sun
	float size = 30.0f;			// size of the sun

	glm::vec3 color = glm::vec3(1.0f, 0.81f, 0.4f);		// halo color
	glm::vec3 coreColor = glm::vec3(1.0f);				// disc color
	float haloStrength = 0.2f;

private:
	unsigned int m_vao = 0;
	unsigned int m_vbo = 0;
	Shader m_shader;
};