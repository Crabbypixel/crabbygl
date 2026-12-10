// Camera: the first-person view. Position and front vector, turned by mouse pitch/yaw;
// GetLookAt builds the view matrix. Owned by OpenGL_3D, used on the renderer thread.
#pragma once
#include <glm/glm.hpp>

class Camera
{
public:
	glm::vec3 position = glm::vec3(0.0f);
	glm::vec3 front = glm::vec3(0.0f);
	glm::vec3 up = glm::vec3(0.0f, 1.0f, 0.0f);
	float lastX = 0.0f;
	float lastY = 0.0f;
	float sensitivity = 0.2f;		// degrees per pixel (config.ini)

private:
	float m_pitch = 0.0f;
	float m_yaw = -90.0f;

	glm::mat4 m_view;

public:
	Camera() = default;	

	void Init(glm::vec3 startPos, glm::vec3 startFront, int screenWidth, int screenHeight);
	const glm::mat4& GetLookAt();

	// We essentially change front using pitch and yaw values.
	void ProcessMouse(float mouseX, float mouseY, int screenWidth, int screenHeight, bool firstMouse);
};