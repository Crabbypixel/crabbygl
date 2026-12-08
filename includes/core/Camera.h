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

private:
	float m_pitch = 0.0f;
	float m_yaw = -90.0f;

	glm::mat4 m_matView;

public:
	Camera() = default;	

	void Init(glm::vec3 vPos, glm::vec3 vFront, int screenWidth, int screenHeight);
	const glm::mat4& getLookAt();

	// We essentially change vCamDir using pitch and yaw values
	void ProcessMouse(float fMousePosX, float fMousePosY, int screenWidth, int screenHeight, bool bFirstMouse);
};