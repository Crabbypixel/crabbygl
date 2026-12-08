#pragma once

#include "rendering/GL.h"

#include "VertexArray.h"
#include "VertexBuffer.h"

enum class BufferType
{
	FLOAT = GL_FLOAT,
	INT = GL_INT
};

class BufferLayout
{
private:
	int m_location;
	int m_stride;

public:
	BufferLayout() : m_location{ 0 }, m_stride{ 0 }
	{}

	// Non-copyable, non-movable
	BufferLayout(const BufferLayout&) = delete;
	BufferLayout(BufferLayout&&) = delete;
	BufferLayout& operator=(const BufferLayout&) = delete;
	BufferLayout& operator=(BufferLayout&&) = delete;

	template<typename T>
	void setBufferLayout(const VertexArray& va, const VertexBuffer<T>& buffer, int count, BufferType type);

	[[nodiscard]]
	int getLocation() const noexcept { return m_location; }

private:
	int getSizeFromType(BufferType type);
};

template<typename T>
void BufferLayout::setBufferLayout(const VertexArray& va, const VertexBuffer<T>& buffer, int count, BufferType type)
{
	va.bind();

	buffer.bind();

	size_t sz = buffer.getVertexCount() * buffer.typeSize;
	glVertexAttribPointer(m_location, count, (GLenum)type, GL_FALSE, sz, reinterpret_cast<const void*>(m_stride));
	glEnableVertexAttribArray(m_location);

	m_stride += count * getSizeFromType(type);
	m_location++;
}

inline int BufferLayout::getSizeFromType(BufferType type)
{
	switch (type)
	{
	case BufferType::FLOAT:
		return sizeof(float);

	case BufferType::INT:
		return sizeof(int);

	default:
		return 0;
	}
}