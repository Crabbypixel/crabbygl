// VertexArray: RAII wrapper for one OpenGL vertex array object.
#pragma once

#include "rendering/GL.h"

class VertexArray
{
private:
	unsigned int m_vertexArrayID = 0;

public:
	VertexArray() = default;

	// Non-copyable, non-movable.
	VertexArray(const VertexArray&) = delete;
	VertexArray(VertexArray&&) = delete;
	VertexArray& operator=(const VertexArray&) = delete;
	VertexArray& operator=(VertexArray&&) = delete;

	void Generate() noexcept;

	void Bind() const noexcept;

	void Unbind() const noexcept;

	unsigned int& GetID() noexcept { return m_vertexArrayID; }

	~VertexArray() noexcept;
};