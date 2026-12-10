#include "rendering/Sun.h"
#include "rendering/GL.h"

Sun::~Sun()
{
	if(m_vbo)
		glDeleteBuffers(1, &m_vbo);
	
	if(m_vao)
		glDeleteVertexArrays(1, &m_vao);
}

void Sun::Init(const std::string& shaderFile)
{
	static constexpr float quad[] =
	{
		-1.0f,  1.0f,
		-1.0f, -1.0f,
		 1.0f, -1.0f,

		-1.0f,  1.0f,
		 1.0f, -1.0f,
		 1.0f,  1.0f
	};

	m_shader.Load(shaderFile);
	
	// Set up UBO for this shader.
	glUniformBlockBinding(m_shader.GetID(), glGetUniformBlockIndex(m_shader.GetID(), "Matrices"), 0);
	
	glGenVertexArrays(1, &m_vao);
	glGenBuffers(1, &m_vbo);

	glBindVertexArray(m_vao);
	glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), (void*)0);
	glBindVertexArray(0);
}

void Sun::Draw(const glm::vec3& cameraPos, const glm::vec3& lightDir)
{
	const glm::vec3 toSun = -glm::normalize(lightDir);

	// Camera-anchored -> no parallax, reads as infinitely far.
	const glm::vec3 sunPos = cameraPos + toSun * distance;

	// Sun orbits in XY plane, Z is normal to sun's direction, never degenerate.
	const glm::vec3 right = glm::normalize(glm::cross(toSun, glm::vec3(0.0f, 0.0f, 1.0f)));
	const glm::vec3 up = glm::cross(right, toSun);

	// Sun is always drawn before the terrain with no depth - terrain overdraws it.
	glDisable(GL_DEPTH_TEST);
	glDepthMask(GL_FALSE);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE);

	m_shader.Use();
	m_shader.SetVec3("uSunWorldPos", sunPos);
	m_shader.SetVec3("uSunRight", right);
	m_shader.SetVec3("uSunUp", up);
	m_shader.SetFloat("uSunSize", size);
	m_shader.SetVec3("uSunColor", color);
	m_shader.SetVec3("uCoreColor", coreColor);
	m_shader.SetFloat("uHaloStrength", haloStrength);

	glBindVertexArray(m_vao);
	glDrawArrays(GL_TRIANGLES, 0, 6);
	glBindVertexArray(0);

	// Restore state
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDisable(GL_BLEND);
	glDepthMask(GL_TRUE);
	glEnable(GL_DEPTH_TEST);
}