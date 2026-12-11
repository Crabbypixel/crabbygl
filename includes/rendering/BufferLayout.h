// BufferLayout: appends vertex attributes to a VAO one at a time, tracking the attribute location
// and byte offset. Used for the axes, crosshair and screen quad.
#pragma once

#include "rendering/GL.h"

#include "rendering/VertexArray.h"
#include "rendering/VertexBuffer.h"

enum class BufferType
{
	FLOAT = GL_FLOAT,
	INT = GL_INT
};

class BufferLayout
{
private:
	int m_location;
	int m_offset;		// running byte offset of the next attribute

public:
	BufferLayout() : m_location{ 0 }, m_offset{ 0 } {}

	// Non-copyable, non-movable.
	BufferLayout(const BufferLayout&) = delete;
	BufferLayout(BufferLayout&&) = delete;
	BufferLayout& operator=(const BufferLayout&) = delete;
	BufferLayout& operator=(BufferLayout&&) = delete;

	template<typename T>
	void SetBufferLayout(const VertexArray& va, const VertexBuffer<T>& buffer, int count, BufferType type);

	[[nodiscard]]
	int GetLocation() const noexcept { return m_location; }

private:
	int GetSizeFromType(BufferType type);
};

template<typename T>
void BufferLayout::SetBufferLayout(const VertexArray& va, const VertexBuffer<T>& buffer, int count, BufferType type)
{
	va.Bind();

	buffer.Bind();

	size_t stride = buffer.GetVertexCount() * buffer.typeSize;
	glVertexAttribPointer(m_location, count, (GLenum)type, GL_FALSE, stride, reinterpret_cast<const void*>(m_offset));
	glEnableVertexAttribArray(m_location);

	m_offset += count * GetSizeFromType(type);
	m_location++;
}

inline int BufferLayout::GetSizeFromType(BufferType type)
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