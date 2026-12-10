// Profiler: building blocks for the K panel. Percentile stats, fixed-size Ring buffers, ScopedTimer
// (section timing), SampleSink (worker job times handed to the renderer under a mutex) and GpuTimer
// (GL_TIME_ELAPSED queries, desktop only).
#pragma once

#include <cstddef>
#include <array>
#include <vector>
#include <chrono>
#include <mutex>

enum class Sec { Physics, Lighting, Streaming, Commit, Sync, Draw, Count };
enum class Job { Terrain, DiskLoad, Light, Mesh, DiskSave, Count };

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
Stats ComputeStats(std::vector<float>& v);	// reorders v

// Memory the OS charges this process.
// A syscall on desktop: sample it with the other stats, not every frame. 0 if unavailable.
[[nodiscard]] size_t ProcessMemoryBytes();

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

	int Count() const noexcept		// valid samples <= N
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
		// If the ring is not full, 0 will be the oldest sample.
		// Once filled, m_head always points to the oldest sample.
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

// Essentially calculates how long this object lived.
class ScopedTimer
{
public:
	explicit ScopedTimer(float& accumulatedMs);		// stamp t0
	~ScopedTimer();									// calculate (now() - t0) and store wherever m_accum references

	ScopedTimer(const ScopedTimer&) = delete;
	ScopedTimer& operator=(const ScopedTimer&) = delete;

private:
	float& m_accum;
	std::chrono::steady_clock::time_point t0;
};

class SampleSink
{
public:
	void Push(float ms);					// any thread
	void Drain(std::vector<float>& out);	// renderer: hand back everything pushed since last drain

private:
	std::mutex m_mutex;
	std::vector<float> m_pending;
};

// GPU time of a frame via GL_TIME_ELAPSED (core in GL 3.3).
// Results are read LAG frames late: reading this frame's result would stall the CPU until the GPU finishes.
class GpuTimer
{
public:
	void Init();
	void Destroy();
	void Begin(Ring<4096>& out);			// harvest the oldest finished query into `out`, then start timing this frame
	void End();

private:
#ifndef __EMSCRIPTEN__
	// Web has no GL_TIME_ELAPSED (WebGL2 core), the methods are empty there.
	static constexpr int LAG = 4;			// results are read LAG frames late
	std::array<unsigned int, LAG> m_queries{};
	std::array<bool, LAG> m_pending{};
	int m_slot = 0;
	bool m_active = false;
#endif
};