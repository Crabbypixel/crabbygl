#include "debug/Profiler.h"

#include <algorithm>
#include <vector>
#include <cmath>

#include "rendering/GL.h"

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
	std::lock_guard<std::mutex> lock(m_mutex);
	m_pending.push_back(ms);
}

void SampleSink::Drain(std::vector<float>& out)
{
	out.clear();
	std::lock_guard<std::mutex> lock(m_mutex);
	out.swap(m_pending);
}

// WebGL2 has no core timer queries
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