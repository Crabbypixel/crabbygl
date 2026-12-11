#include "rendering/VertexArray.h"

void VertexArray::Generate() noexcept
{
	glGenVertexArrays(1, &m_vertexArrayID);
	glBindVertexArray(m_vertexArrayID);
}

void VertexArray::Bind() const noexcept
{
	glBindVertexArray(m_vertexArrayID);
}

void VertexArray::Unbind() const noexcept
{
	glBindVertexArray(0);
}

VertexArray::~VertexArray() noexcept
{
	if (m_vertexArrayID != 0)
		glDeleteVertexArrays(1, &m_vertexArrayID);
}