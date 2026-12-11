// VertexBuffer: RAII wrapper for one OpenGL array buffer, templated on the element type.
#pragma once

#include "rendering/GL.h"

template<typename T = float>
class VertexBuffer
{
private:
	unsigned int m_vertexBufferID = 0;
	size_t m_bufferBytes = 0;
	size_t m_vertexCount = 0;
public:
	static constexpr size_t typeSize = sizeof(T);

	VertexBuffer() = default;

	// Non-copyable, non-movable.
	VertexBuffer(const VertexBuffer&) = delete;
	VertexBuffer(VertexBuffer&&) = delete;
	VertexBuffer& operator=(const VertexBuffer&) = delete;
	VertexBuffer& operator=(VertexBuffer&&) = delete;

	void Generate(size_t vertexCount) noexcept;

	void Bind() const noexcept;

	void Unbind() const noexcept;

	void SetBuffer(size_t bytes, const void* data) noexcept;

	[[nodiscard]] size_t GetVertexCount() const noexcept;

	size_t GetBufferBytes() const noexcept;

	[[nodiscard]] unsigned int GetID() const noexcept;

	~VertexBuffer() noexcept;
};

template<typename T>
void VertexBuffer<T>::Generate(size_t vertexCount) noexcept
{
	m_vertexCount = vertexCount;

	glGenBuffers(1, &m_vertexBufferID);
	glBindBuffer(GL_ARRAY_BUFFER, m_vertexBufferID);
}

template<typename T>
void VertexBuffer<T>::Bind() const noexcept
{
	glBindBuffer(GL_ARRAY_BUFFER, m_vertexBufferID);
}

template<typename T>
void VertexBuffer<T>::Unbind() const noexcept
{
	glBindBuffer(GL_ARRAY_BUFFER, 0);
}

template<typename T>
void VertexBuffer<T>::SetBuffer(size_t bytes, const void* data) noexcept
{
	m_bufferBytes = bytes;
	glBufferData(GL_ARRAY_BUFFER, bytes, data, GL_STATIC_DRAW);
}

template<typename T>
size_t VertexBuffer<T>::GetBufferBytes() const noexcept
{
	return m_bufferBytes;
}

template<typename T>
size_t VertexBuffer<T>::GetVertexCount() const noexcept
{
	return m_vertexCount;
}

template<typename T>
unsigned int VertexBuffer<T>::GetID() const noexcept
{
	return m_vertexBufferID;
}

template<typename T>
VertexBuffer<T>::~VertexBuffer() noexcept
{
	if (m_vertexBufferID != 0)
		glDeleteBuffers(1, &m_vertexBufferID);
}