#include "core/Camera.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

void Camera::Init(glm::vec3 startPos, glm::vec3 startFront, int screenWidth, int screenHeight)
{
	position = startPos;
	lastX = screenWidth / 2.0f;
	lastY = screenHeight / 2.0f;
	front = startFront;
	m_view = glm::lookAt(position, position + front, up);
}

const glm::mat4& Camera::GetLookAt()
{
	return m_view;
}

void Camera::ProcessMouse(float mouseX, float mouseY, int screenWidth, int screenHeight, bool firstMouse)
{
	if (firstMouse)
	{
		lastX = screenWidth / 2.0f;
		lastY = screenHeight / 2.0f;
	}

	else
	{
		float offsetX = mouseX - lastX;
		float offsetY = lastY - mouseY;

		lastX = mouseX;
		lastY = mouseY;

		float sensitivity = 0.2f;
		offsetX *= sensitivity;
		offsetY *= sensitivity;

		m_yaw += offsetX;
		m_pitch += offsetY;

		if (m_pitch > 89.9f)
			m_pitch = 89.9f;
		else if (m_pitch < -89.9f)
			m_pitch = -89.9f;

		glm::vec3 direction;
		direction.x = cosf(glm::radians(m_yaw)) * cosf(glm::radians(m_pitch));
		direction.y = sinf(glm::radians(m_pitch));
		direction.z = sinf(glm::radians(m_yaw)) * cosf(glm::radians(m_pitch));
		front = glm::normalize(direction);
	}

	m_view = glm::lookAt(position, position + front, up);
}