#include "core/Camera.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

void Camera::Init(glm::vec3 vPos, glm::vec3 vFront, int screenWidth, int screenHeight)
{
	position = vPos;
	lastX = screenWidth / 2.0f;
	lastY = screenHeight / 2.0f;

	front = vFront;
	m_matView = glm::lookAt(position, position + front, up);
}

const glm::mat4& Camera::getLookAt()
{
	return m_matView;
}

// We essentially change vCamDir using pitch and yaw values
void Camera::ProcessMouse(float fMousePosX, float fMousePosY, int screenWidth, int screenHeight, bool bFirstMouse)
{
	if (bFirstMouse)
	{
		lastX = screenWidth / 2.0f;
		lastY = screenHeight / 2.0f;
	}

	else
	{
		float offsetX = fMousePosX - lastX;
		float offsetY = lastY - fMousePosY;

		lastX = fMousePosX;
		lastY = fMousePosY;

		float fSensitivity = 0.2f;
		offsetX *= fSensitivity;
		offsetY *= fSensitivity;

		m_yaw += offsetX;
		m_pitch += offsetY;

		if (m_pitch > 89.9f)
			m_pitch = 89.9f;
		else if (m_pitch < -89.9f)
			m_pitch = -89.9f;

		glm::vec3 vDirection;
		vDirection.x = cosf(glm::radians(m_yaw)) * cosf(glm::radians(m_pitch));
		vDirection.y = sinf(glm::radians(m_pitch));
		vDirection.z = sinf(glm::radians(m_yaw)) * cosf(glm::radians(m_pitch));
		front = glm::normalize(vDirection);
	}

	m_matView = glm::lookAt(position, position + front, up);
}