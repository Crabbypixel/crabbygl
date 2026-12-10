// OpenGL_3D: the window and engine base class. Creates the GLFW window and GL context, runs the main
// thread (GLFW events, key polling) and the renderer thread (the derived Window's Setup/Update/Destroy),
// and hands input to the renderer as per-frame snapshots. Web: one rAF callback (WebTick) replaces both loops.
#pragma once

// IMPORTANT: GLAD must be included BEFORE GLFW.
#include "rendering/GL.h"
#include <GLFW/glfw3.h>

#ifdef __EMSCRIPTEN__
#include <emscripten/html5.h>	// pointer lock API
#endif

// GLM (math library)
#include <glm/glm.hpp>

// Camera
#include "core/Camera.h"

// Image
#include "stb/stb_image.h"

#include <string>
#include <chrono>
#include <exception>
#include <atomic>
#include <mutex>
#include <vector>
#include <numbers>

// Constants
inline constexpr float PI = std::numbers::pi_v<float>;

class OpenGL_3D
{
private:
	// Window width and height
	int m_width = 0;
	int m_height = 0;

	// Window title name
	std::string m_appName;

	// Atomic variable for running the engine
	std::atomic<bool> m_isRunning{ false };

	static constexpr int MAX_MOUSE_BUTTONS = 3;
	static constexpr int MAX_KEYS = GLFW_KEY_LAST + 1;		// maximum number of keys supported in GLFW, GLFW_KEY_LAST is a valid key, arrays are indexed by key code

	// Key state structure.
	struct sKeyState
	{
		bool pressed;
		bool released;
		bool held;
	} m_keys[MAX_KEYS] = {}, m_mouse[MAX_MOUSE_BUTTONS] = {};

	// Arrays to store key states
	short m_keyNewState[MAX_KEYS] = { 0 };
	short m_keyOldState[MAX_KEYS] = { 0 };

	std::mutex m_keyMutex;				// locks access to m_keyRaw
	bool m_keyRaw[MAX_KEYS] = {};		// main thread writes, renderer thread swaps to local buffer using mutex

	// Mouse variables
	// Mouse button state
	short m_mouseOldState[MAX_MOUSE_BUTTONS] = { 0 };
	short m_mouseNewState[MAX_MOUSE_BUTTONS] = { 0 };

	// Mouse position - varies all the time.
	std::atomic<float> m_mousePosX = 0.0f;
	std::atomic<float> m_mousePosY = 0.0f;

	// Per frame mouse positions as m_mousePos may vary per frame (as it is updated from main thread).
	float m_mousePosXFrame = 0.0f;
	float m_mousePosYFrame = 0.0f;

	// Mouse scroll wheel
	// Written by main-thread GLFW callbacks, read by renderer thread.
	// Must be atomic to avoid undefined behavior and compiler register-caching.
	std::atomic<int>  m_mouseScroll{ 0 };
	std::atomic<bool> m_mouseButtonHeld[MAX_MOUSE_BUTTONS]{ false };  // per-button

	// Renderer-thread-only snapshot for m_mouseScroll, updated once per frame
	// by exchange(0) to drain the atomic into a stable value for the frame.
	// This can be read only once as reading this will cause it to reset to 0,
	// as the main thread can update the scroll at any time, we want to flush out asap.
	int m_mouseScrollFrame = 0;

	/* ImGui input forwarding
	 * GLFW delivers input on the main thread, but ImGui lives on the renderer thread.
	 * ImGui's own GLFW callbacks push straight into io's event queue -> races ImGui::NewFrame()
	 * (ImVector realloc under the reader = heap corruption). So callbacks only record raw events
	 * here, and the renderer replays them into ImGuiIO before NewFrame.
	 */
	struct UiEvent
	{
		enum class Type : uint8_t { Key, Char, CursorPos, MouseButton, Scroll, Focus } type;
		int a = 0, b = 0, c = 0, d = 0;		// key: key, scancode, action, mods | Char: codepoint | MouseButton: button, action | Focus: focused
		double x = 0.0, y = 0.0;			// scroll offsets | Cursor position
	};
	std::mutex m_uiEventMutex;				// guards m_uiEvents only; held for one push_back or one swap
	std::vector<UiEvent> m_uiEvents;		// main thread appends
	std::vector<UiEvent> m_uiEventsDrain;	// renderer-thread-only: swap target so neither side reallocates every frame

	void PushUiEvent(const UiEvent& e);

	// Atomic variable for cursor visibility - renderer writes, main reads.
	std::atomic<bool> m_cursorVisible{ false };

	bool m_lastCursorVisible{ false };		// main thread only: last mode applied via glfwSetInputMode

	// Renderer thread only:
	std::chrono::steady_clock::time_point m_frameLast{};

	// Set by renderer thread if Setup()/Frame() threw, rethrown by Start() after join.
	std::exception_ptr m_rendererError;

protected:
	// GLFW window pointer
	GLFWwindow* window;

	// Mouse state enum
	enum class Mouse
	{
		LEFT = 0,
		RIGHT = 1,
		MIDDLE = 2,
		SCROLL_UP = 3,
		SCROLL_DOWN = 4
	};

	bool paused = false;				// engine pause flag, disables camera and stops view/projection matrix updates
	bool shouldUpdateCamera = true;		// set to false to disable camera controls and view/projection updates

	// Call from Update(), the atomic m_cursorVisible flag toggles cursor visibility.
	// GLFW only allows cursor visibility to be changed from the main thread.
	void RequestCursor(bool visible) noexcept { m_cursorVisible.store(visible, std::memory_order_relaxed); }

	// Renderer thread: call once per frame before ImGui::NewFrame().
	void DrainUiEvents();

private:
	// Main renderer thread which constantly renders to the screen.
	void RendererThread();

	/* One renderer iteration: input snapshot -> Update() -> camera -> swap.
	 * Desktop: RendererThread loops it.
	 * Web: WebTick calls it once per browser frame on the browser main thread
	 * (no separate renderer thread exists there).
	 * Returns m_isRunning; false once Update() asked to stop. */
	bool Frame();

	// One main-thread iteration: title, cursor mode, quit checks, glfwPollEvents, PollKeys.
	// Desktop: Start() loops it. Web: WebTick calls it right before Frame.
	void MainThreadTick();

	// Main thread only: show/capture the mouse.
	// Desktop: glfwSetInputMode; Web: browser pointer lock, which must be granted inside a user gesture.
	void ApplyCursorMode(bool visible);

#ifdef __EMSCRIPTEN__
	// emscripten_set_main_loop_arg callback; p = this.
	static void WebTick(void* p);

	// Browser dropped/granted pointer lock (e.g. user pressed ESC); p = this.
	static EM_BOOL PointerLockChanged(int eventType, const EmscriptenPointerlockChangeEvent* e, void* p);
#endif

	// Update key and mouse states and update camera parameters.
	void UpdateCameraControls(float fElapsedTime);

	// Update projection matrix UBOs
	void UpdateProjectionMatrix();

	// Update view matrix using UBOs
	void UpdateViewMatrix();

public:
	// No copying or moving - the window and OpenGL context should be unique and not duplicated.
	OpenGL_3D(const OpenGL_3D&) = delete;
	OpenGL_3D(OpenGL_3D&&) = delete;
	OpenGL_3D& operator=(const OpenGL_3D&) = delete;
	OpenGL_3D& operator=(OpenGL_3D&&) = delete;

	float timeSinceStart = 0.0f;
	std::atomic<bool> firstMouse = true;

	Camera camera;
	glm::mat4 projection;
	float fov = 80.0f;
	float defaultFov = 80.0f;			// C-zoom springs back to this

	// Using a Uniform Buffer Object (UBO) to store the projection & view matrices
	// in VRAM allows multiple shaders to access this matrix directly,
	// eliminating the need for repeated CPU - GPU calls each time.
	// Created by Renderer (emplaced in Window::Setup).
	unsigned int uboMatrices = 0;	// 0 until Setup() creates it: glDeleteBuffers ignores 0, so a failed Setup() cleans up safely

	[[nodiscard]] int ScreenWidth() const noexcept { return m_width; }
	[[nodiscard]] int ScreenHeight() const noexcept { return m_height; }
	[[nodiscard]] float GetMousePosX() const noexcept { return m_mousePosXFrame; }
	[[nodiscard]] float GetMousePosY() const noexcept { return m_mousePosYFrame; }
	[[nodiscard]] Mouse GetMouseScroll() const noexcept { return (Mouse)m_mouseScrollFrame; }
	[[nodiscard]] sKeyState GetMouseButton(Mouse button) const { return m_mouse[(int)button]; }
	[[nodiscard]] sKeyState GetKey(int nKeyID) const { return m_keys[nKeyID]; }

	OpenGL_3D() : m_width(0), m_height(0), window(nullptr) {}

	virtual ~OpenGL_3D();			// has virtual functions; safe if ever deleted through a base pointer

	void ConstructWindow(int width, int height, std::string windowName, [[maybe_unused]] bool vsync);

	void Start();

	void ErrorLog(const std::string& str = "");

protected:
	// Virtual functions
	// Has to be overridden by subclasses.
	virtual bool Setup() = 0;
	virtual bool Update(float fElapsedTime) = 0;

	// Optional to override.
	virtual void Destroy() {}

	// Private functions
private:
	[[noreturn]] void Error(const std::string& message);

	void DisplayGPU();

	// Called from main thread - captures key strokes.
	void PollKeys();

	// Callback functions used by GLFW
	static void mouse_callback(GLFWwindow* window, double xPos, double yPos);
	static void scroll_callback(GLFWwindow* window, double xOffset, double yOffset);
	static void mouse_button_callback(GLFWwindow* window, int button, int action, int mods);
	static void key_callback(GLFWwindow* window, int key, int scancode, int action, int mods);
	static void char_callback(GLFWwindow* window, unsigned int codepoint);
	static void focus_callback(GLFWwindow* window, int focused);
};