// DebugUI: the ImGui side of the renderer thread. Owns the ImGui GL backend (Init/Shutdown), starts
// and ends the ImGui frame, and draws the F3 debug window and, on K, the profiler panel.
// The ImGui context itself is created on the main thread (OpenGL_3D::Start).
#pragma once

class Game;
class Renderer;
class FrameProfiler;

class DebugUI
{
public:
	void Init();				// Context current: ImGui GL backend
	void Shutdown();			// Before the context is released (Window::Destroy)

	// Call after OpenGL_3D::DrainUiEvents(), before any ImGui call this frame
	void NewFrame(float dt, int screenWidth, int screenHeight);

	// Debug window (F3) + profiler panel (K)
	void Draw(Game& game, Renderer& renderer, FrameProfiler& profiler);

	// Last draw of the frame, on top of the framebuffer quad
	void Render();

	bool openDebugWindow = true;

	// Profiler
	bool openProfiler = false;

private:
	// Offsets from the current block, not absolute coordinates
	int teleportX = 0;
	int teleportY = 0;
	int teleportZ = 0;
};