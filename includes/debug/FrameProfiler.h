// FrameProfiler: per-frame timing for the K panel. Section timers (Acc), frame/CPU/tick/GPU rings,
// worker job stats drained from World's sinks every 0.5 s, and the panel that shows them.
// Renderer thread only, like everything it reads (World's sinks have their own mutex).
#pragma once
#include "debug/Profiler.h"
#include "world/World.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <utility>
#include <vector>

class FrameProfiler
{
public:
	void Init();		// GPU timer queries: needs the GL context
	void Destroy();		// before the context is released (Window::Destroy)

	// Timestamp before running the current frame.
	void BeginFrame() { frameT0 = std::chrono::steady_clock::now(); }

	// Store time elapsed after running each section in the accumulator array.
	float& Acc(Sec s) { return secAccumulator[static_cast<size_t>(s)]; }

	// Physics: total ms of this frame's tick run, split evenly over its ticks.
	void AddPhysics(float ms, int ticks);

	// Timestamp before drawing + actual GPU work starts here.
	void StartRenderTimer();

	// After the last GL call of the frame (ImGui).
	void EndGpuTimer() { gpuTimer.End(); }

	// Push this frame into the rings; every 0.5 s recompute stats and drain World's job sinks.
	void EndFrame(float dt, World& world);

	void DrawWindow();

	static float MsSince(std::chrono::steady_clock::time_point t0) { return std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count(); }

private:
	Ring<4096> frameRing, updateRing, tickRing, gpuRing;	// ring array data structure
	std::vector<float> frameTimeWindow;						// vector holding the ring data (for calculating stats)
	Stats frameStats, cpuStats, tickStats, gpuStats;		// struct containing all profiling values for this profiler
	float statsTimer = 0.0f;
	GpuTimer gpuTimer;										// to actually measure the time taken for OpenGL to draw things on the screen

	static constexpr size_t SEC_COUNT = static_cast<size_t>(Sec::Count);
	std::array<float, SEC_COUNT> secAccumulator{};			// this frame's ms per section, zeroed at frame end
	std::array<Ring<4096>, SEC_COUNT> secRings;				// rings for each section
	std::array<Stats, SEC_COUNT> secStats;					// stats for each section

	std::chrono::steady_clock::time_point frameT0;			// timestamp before running the current frame
	std::chrono::steady_clock::time_point drawT0;			// timestamp before drawing things on screen

	template<size_t N>
	Stats StatsOf(const Ring<N>& r) { r.CopyTo(frameTimeWindow); return ComputeStats(frameTimeWindow); }

	// Profiling for load, mesh and save workers.
	static constexpr size_t JOB_COUNT = std::to_underlying(Job::Count);
	std::array<Ring<2048>, JOB_COUNT> jobRings;				// pooled across all worker threads
	std::array<Stats, JOB_COUNT> jobStats;					// per-job stats
	std::vector<float> drained;

	std::array<float, JOB_COUNT> jobsPerSecond{};			// jobs per second for this window
	std::array<float, JOB_COUNT> busyMs{};					// sum of job ms this window
	float genUtil = 0.0f, meshUtil = 0.0f;
	World::QueueDepths queues;
	World::MemoryStats memStats;
	size_t processBytes = 0;
};