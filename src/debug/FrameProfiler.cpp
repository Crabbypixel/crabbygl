#include "debug/FrameProfiler.h"

#include "imgui/imgui_includes.h"

#include <algorithm>
#include <cstdio>
#include <iterator>

void FrameProfiler::Init()
{
	// Initialize GPU timer
	gpuTimer.Init();
}

void FrameProfiler::Destroy()
{
	gpuTimer.Destroy();		// delete the GPU timer's queries while the GL context is still current
}

void FrameProfiler::AddPhysics(float ms, int ticks)
{
	Acc(Sec::Physics) += ms;

	// Calculate profile for each tick update during one physics simulation run.
	for (int i = 0; i < ticks; ++i)
		tickRing.Push(ms / ticks);
}

void FrameProfiler::StartRenderTimer()
{
	// Time before drawing
	drawT0 = std::chrono::steady_clock::now();

	// Actual GPU timer starts here
	gpuTimer.Begin(gpuRing);
}

void FrameProfiler::EndFrame(float dt, World& world)
{
	Acc(Sec::Draw) += MsSince(drawT0);

	frameRing.Push(dt * 1000.0f);
	updateRing.Push(MsSince(frameT0));

	// Push all time taken by each section into their respective array rings.
	for (size_t i = 0; i < SEC_COUNT; ++i)
	{
		secRings[i].Push(secAccumulator[i]);
		secAccumulator[i] = 0.0f;
	}

	statsTimer += dt;
	if (statsTimer >= 0.5f)
	{
		const float windowS = statsTimer;
		statsTimer = 0.0f;

		// Get stats for each section
		frameStats = StatsOf(frameRing);
		cpuStats = StatsOf(updateRing);
		tickStats = StatsOf(tickRing);
		gpuStats = StatsOf(gpuRing);
		for (size_t i = 0; i < SEC_COUNT; ++i)
			secStats[i] = StatsOf(secRings[i]);

		// Calculate the time taken for each thread job type, pooled across all workers (Terrain gen, DiskLoad, Lighting or Meshing).
		for (size_t j = 0; j < JOB_COUNT; ++j)
		{
			world.JobSink(static_cast<Job>(j)).Drain(drained);

			jobsPerSecond[j] = drained.size() / windowS;		// jobs completed per second

			// Worker-ms spent on this job type this window (all workers).
			float busy = 0.0f;
			for (float ms : drained)
			{
				busy += ms;
				jobRings[j].Push(ms);
			}

			busyMs[j] = busy;
			jobStats[j] = StatsOf(jobRings[j]);
		}

		// Calculate worker thread utilization
		auto J = [](Job j) { return static_cast<size_t>(j); };
		const float windowMs = windowS * 1000.0f;

		const int genWorkers = world.LoadWorkerCount();
		const int meshWorkers = world.MeshWorkerCount();

		genUtil = genWorkers > 0 ? (busyMs[J(Job::Terrain)] + busyMs[J(Job::DiskLoad)] + busyMs[J(Job::Light)]) / (windowMs * genWorkers) : 0.0f;
		meshUtil = meshWorkers > 0 ? busyMs[J(Job::Mesh)] / (windowMs * meshWorkers) : 0.0f;

		queues = world.GetQueueDepths();
		memStats = world.GetMemoryStats();
		processBytes = ProcessMemoryBytes();
	}
}

void FrameProfiler::DrawWindow()
{
	auto StatRow = [](const char* name, const Stats& s)
	{
		ImGui::TableNextRow();
		ImGui::TableNextColumn(); ImGui::TextUnformatted(name);
		for (float v : { s.mean, s.p50, s.p95, s.p99, s.p999, s.max })
		{
			ImGui::TableNextColumn();
			ImGui::Text("%.2f", v);
		}
	};

	// First use only: pin to the top-right corner (pivot (1, 0) anchors the window's right edge).
	ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x, 0.0f), ImGuiCond_FirstUseEver, ImVec2(1.0f, 0.0f));
	ImGui::Begin("Profiler Statistics");
	ImGui::Text("Frames: %d", frameStats.n);
	ImGui::Text("Mean: %.2f ms (%.0f FPS)", frameStats.mean, (frameStats.mean > 0.0f) ? 1000.0f / frameStats.mean : 0.0f);

	const float chunksPerSec = jobsPerSecond[std::to_underlying(Job::Terrain)] + jobsPerSecond[std::to_underlying(Job::DiskLoad)];
	ImGui::Text("Gen:  %4.0f chunks/s  util %3.0f%%  queue %d", chunksPerSec, std::min(genUtil, 9.99f) * 100.0f, queues.load);
	ImGui::Text("Mesh: %4.0f meshes/s  util %3.0f%%  queue %d  staged %d", jobsPerSecond[std::to_underlying(Job::Mesh)], std::min(meshUtil, 9.99f) * 100.0f, queues.mesh, queues.meshStaged);
	ImGui::Text("Save: %4.0f chunks/s  pending %d", jobsPerSecond[std::to_underlying(Job::DiskSave)], queues.save);

	// Process = what the OS charges; chunks + meshes = what the engine holds.
	constexpr double MiB = 1024.0 * 1024.0;
	ImGui::Text("RAM: process %.0f MiB      chunks %zu = %.0f MiB   meshes (GPU) %.0f MiB",
		processBytes / MiB, memStats.chunks, memStats.chunkBytes / MiB, memStats.meshBytes / MiB);

	const float yMax = 66.67f; // keeps 120, 60, 30, and 15 FPS clearly readable
	ImGui::PlotLines("##frametime", frameRing.Data(), frameRing.Count(), frameRing.Oldest(),
		nullptr, 0.0f, yMax, ImVec2(-1.0f, 100.0f));

	const ImGuiStyle& st = ImGui::GetStyle();
	const ImVec2 lo(ImGui::GetItemRectMin().x + st.FramePadding.x, ImGui::GetItemRectMin().y + st.FramePadding.y);
	const ImVec2 hi(ImGui::GetItemRectMax().x - st.FramePadding.x, ImGui::GetItemRectMax().y - st.FramePadding.y);
	ImDrawList* dl = ImGui::GetWindowDrawList();

	for (float ms : { 8.33f, 16.67f, 33.3f, 66.67f }) // 120 / 60 / 30 / 15 FPS
	{
		const float y = hi.y - (ms / yMax) * (hi.y - lo.y);
		dl->AddLine(ImVec2(lo.x, y), ImVec2(hi.x, y), IM_COL32(255, 255, 255, 50));
		char label[24];
		std::snprintf(label, sizeof(label), "%.1f ms (%.0f FPS)", ms, 1000.0f / ms);
		dl->AddText(ImVec2(lo.x + 2.0f, y), IM_COL32(255, 255, 255, 140), label);
	}

	// Red warning banner if your worst frame hit <= 1 FPS (1000 ms).
	if (frameStats.max >= 1000.0f)
	{
		dl->AddText(ImVec2(hi.x - 150.0f, lo.y + 2.0f), IM_COL32(255, 80, 80, 220), "SPIKE >= 1000ms (1 FPS)");
	}

	if (ImGui::BeginTable("stats", 7, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg))
	{
		for (const char* h : { "ms", "mean", "p50", "p95", "p99", "p99.9", "max" })
			ImGui::TableSetupColumn(h);
		ImGui::TableHeadersRow();                  // headers BEFORE any row

		StatRow("Frame", frameStats);
		StatRow("CPU (Update)", cpuStats);
		StatRow("Physics tick", tickStats);
		StatRow("GPU (draw)", gpuStats);

		static constexpr const char* SEC_NAMES[] = { "Physics", "Lighting", "Streaming", "Commit", "Sync", "Draw" };
		static_assert(std::size(SEC_NAMES) == SEC_COUNT);
		for (std::size_t i = 0; i < SEC_COUNT; ++i)
			StatRow(SEC_NAMES[i], secStats[i]);

		static constexpr const char* JOB_NAMES[] = { "Terrain gen", "Disk load", "Local light", "Mesh build", "Disk save" };
		static_assert(std::size(JOB_NAMES) == JOB_COUNT);
		for (size_t j = 0; j < JOB_COUNT; ++j)
			StatRow(JOB_NAMES[j], jobStats[j]);

		ImGui::EndTable();
	}

	if (ImGui::Button("Reset"))
	{
		frameRing.Clear(); updateRing.Clear(); tickRing.Clear(); gpuRing.Clear();
		for (auto& r : secRings) r.Clear();
		for (auto& r : jobRings) r.Clear();

		statsTimer = 0.5f;
	}

	ImGui::End();
}