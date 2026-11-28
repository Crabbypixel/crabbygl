#pragma once

#include <cstddef>
#include <array>
#include <vector>
#include <chrono>

enum class Sec { Physics, Lighting, Streaming, Commit, Sync, Draw, Count };

struct Stats
{
	float mean = 0.0f;
	float max = 0.0f;
	float p50 = 0.0f;
	float p95 = 0.0f;
	float p99 = 0.0f;
	float p999 = 0.0f;
	int n = 0;
};
Stats ComputeStats(std::vector<float>& v);	// Reorders v

template<size_t N>
class Ring
{
public:
	void Push(float value) noexcept		// O(1), overwrites oldest when full
	{ 
		m_data[m_head] = value;
		m_head = (m_head + 1) % N;
		if (m_count < N) ++m_count;
	}

	int Count() const noexcept		// Valid samples,<= N
	{ 
		return static_cast<int>(m_count);
	}

	const float* Data() const
	{ 
		return m_data.data();
	}

	int Oldest() const noexcept
	{
		// Index of oldest sample
		// If the ring is not full, 0 will be the oldest sample
		// Once filled, m_head always points to the oldest sample
		return m_count < N ? 0 : static_cast<int>(m_head);
	}

	void Clear() noexcept { m_head = 0; m_count = 0; }

	void CopyTo(std::vector<float>& out) const
	{
		out.assign(m_data.begin(), m_data.begin() + m_count);
	}

private:
	std::array<float, N> m_data{};
	size_t m_head = 0;		// next write slot
	size_t m_count = 0;
};

class ScopedTimer
{
public:
	explicit ScopedTimer(float& accumulatedMs);		// Stamp t0
	~ScopedTimer();

	ScopedTimer(const ScopedTimer&) = delete;
	ScopedTimer& operator=(const ScopedTimer&) = delete;

private:
	float& m_accum;
	std::chrono::steady_clock::time_point t0;
};