#include "debug/Profiler.h"

#include <algorithm>
#include <cmath>

#include "rendering/GL.h"

#if defined(__EMSCRIPTEN__)
#include <emscripten/heap.h>
#elif defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX                    // MinGW's libstdc++ already defines it
#define NOMINMAX                    // windows.h would otherwise turn std::min/std::max into macros
#endif
#include <windows.h>
#include <psapi.h>                  // K32GetProcessMemoryInfo lives in kernel32
#else
#include <cstdio>
#include <unistd.h>
#endif

size_t ProcessMemoryBytes()
{
#if defined(__EMSCRIPTEN__)
	// The wasm heap only grows, so this is the high-water mark, not what is in use right now.
	return emscripten_get_heap_size();
#elif defined(_WIN32)
	PROCESS_MEMORY_COUNTERS pmc{};
	if (K32GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
		return pmc.WorkingSetSize;
	return 0;
#else
	// /proc/self/statm: "size resident shared ..." in pages; resident = RSS.
	std::FILE* f = std::fopen("/proc/self/statm", "r");
	if (!f)
		return 0;

	unsigned long size = 0, resident = 0;
	const int read = std::fscanf(f, "%lu %lu", &size, &resident);
	std::fclose(f);

	return read == 2 ? static_cast<size_t>(resident) * static_cast<size_t>(sysconf(_SC_PAGESIZE)) : 0;
#endif
}

Stats ComputeStats(std::vector<float>& v)
{
	if (v.empty())
		return {};

	const int n = static_cast<int>(v.size());

	// Mean & Max
	float sum = 0.0f;
	float maxMs = v[0];
	for (int i = 0; i < n; i++)
	{
		sum += v[i];
		maxMs = std::max(maxMs, v[i]);
	}

	const float meanMs = sum / n;

	// Calculate pX ms
	std::sort(v.begin(), v.end());

	auto rank = [n](double p) { size_t k = (size_t)std::ceil(p * n); return k == 0 ? 0 : k - 1; };

	const int k50 = rank(0.50);
	const int k95 = rank(0.95);
	const int k99 = rank(0.99);
	const int k999 = rank(0.999);

	return { .mean = meanMs, .max = maxMs, .p50 = v[k50], .p95 = v[k95], .p99 = v[k99], .p999 = v[k999], .n = n };
}

ScopedTimer::ScopedTimer(float& accumulatedMs) : m_accum(accumulatedMs), t0(std::chrono::steady_clock::now()) {}

ScopedTimer::~ScopedTimer()
{
	m_accum += std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

void SampleSink::Push(float ms)
{
	std::lock_guard lock(m_mutex);
	m_pending.push_back(ms);
}

void SampleSink::Drain(std::vector<float>& out)
{
	out.clear();
	std::lock_guard lock(m_mutex);
	out.swap(m_pending);
}

// WebGL2 has no core timer queries.
void GpuTimer::Init()
{
#ifndef __EMSCRIPTEN__
	glGenQueries(LAG, m_queries.data());
#endif
}

void GpuTimer::Destroy()
{
#ifndef __EMSCRIPTEN__
	if (m_active) glEndQuery(GL_TIME_ELAPSED);
	glDeleteQueries(LAG, m_queries.data());
	m_queries = {}; m_pending = {}; m_active = false;
#endif
}

void GpuTimer::Begin([[maybe_unused]] Ring<4096>& out)
{
#ifndef __EMSCRIPTEN__
	const GLuint q = m_queries[m_slot];
	if (m_pending[m_slot])
	{
		GLint available = 0;
		glGetQueryObjectiv(q, GL_QUERY_RESULT_AVAILABLE, &available);
		if (!available)
			return;		// GPU more than LAG frames behind: skip timing this frame rather than block

		GLuint64 ns = 0;
		glGetQueryObjectui64v(q, GL_QUERY_RESULT, &ns);
		out.Push(static_cast<float>(static_cast<double>(ns) * 1e-6));
		m_pending[m_slot] = false;
	}
	glBeginQuery(GL_TIME_ELAPSED, q);
	m_active = true;
#endif
}

void GpuTimer::End()
{
#ifndef __EMSCRIPTEN__
	if (!m_active) return;
	glEndQuery(GL_TIME_ELAPSED);
	m_pending[m_slot] = true;
	m_slot = (m_slot + 1) % LAG;
	m_active = false;
#endif
}