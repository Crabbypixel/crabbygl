// Renderer: every GL object Window used to own. The off-screen framebuffer, the Matrices UBO, the
// sky quad, sun and moon, axes, crosshair, chunk borders, hotbar and inventory UI, and the
// per-frame uniforms of the chunk shader. World's own meshes stay in World's ChunkRenderer.
//
// Lifetime: Window creates it in Setup() and destroys it in Destroy(), both on the renderer thread
// while the GL context is current. Before CP8 these objects died when main() returned, after the
// context was released and glfwTerminate() had run, so their glDelete* calls had no context (H-2).
#pragma once
#include "rendering/GL.h"

#include "core/Camera.h"
#include "debug/ChunkDebug.h"
#include "rendering/BufferLayout.h"
#include "rendering/Shader.h"
#include "rendering/Sun.h"
#include "rendering/UIRenderer.h"
#include "rendering/VertexArray.h"
#include "rendering/VertexBuffer.h"

#include <glm/glm.hpp>

class DayNightCycle;
class Game;
class Inventory;

class Renderer
{
public:
	// Throws on a missing shader, texture or an incomplete framebuffer (caught in RendererThread).
	// Creates the Matrices UBO into uboMatrices: OpenGL_3D owns that handle and deletes it after Destroy()
	Renderer(int screenWidth, int screenHeight, unsigned int& uboMatrices);
	~Renderer();

	// Owns GL objects: never copied
	Renderer(const Renderer&) = delete;
	Renderer& operator=(const Renderer&) = delete;

	// World draws its chunks with this shader (World::SetChunkShader)
	[[nodiscard]] Shader& ChunkShader() noexcept { return chunkMeshShader; }
	[[nodiscard]] ChunkDebug& GetChunkDebug() noexcept { return chunkDebug; }

	// Bind the off-screen framebuffer and clear it to the horizon color
	void BeginFramebuffer(const DayNightCycle& dayCycle);

	// Chunk shader uniforms, sky, sun & moon, world, chunk borders, axes
	void DrawWorld(Game& game, Camera& camera, const glm::mat4& projection);

	// UI pass: crosshair and hotbar
	void BeginUI(const Inventory& inventory);

	// Inventory screen + icons + highlight. Returns the slot under the mouse, -1 if none
	int DrawInventory(const Inventory& inventory, float mouseX, float mouseY);

	// Draw held item above all
	void DrawHeldItem(const Inventory& inventory, float mouseX, float mouseY) { uiRenderer.DrawHeldItem(inventory, mouseX, mouseY); }

	// End the UI pass and draw the framebuffer texture to the screen
	void EndFramebuffer();

	// Toggles (keys in Window, sliders in DebugUI)
	float minLight = 0.115f;
	bool isAOEnabled = true;
	bool shouldDrawAsWireframe = false;

private:
	void InitShaders();
	void RenderAxis();
	void RenderCrosshair();

	int m_screenWidth = 0;
	int m_screenHeight = 0;

	// Axes
	VertexArray axesVAO;
	VertexBuffer<float> axesVBO;
	BufferLayout axesLayout;

	// Quad
	VertexArray quadVAO;
	VertexBuffer<float> quadVBO;
	BufferLayout quadLayout;

	// Crosshair
	VertexArray crosshairVAO;
	VertexBuffer<float> crosshairVBO;
	BufferLayout crosshairLayout;

	// Shaders
	Shader axesShader;
	Shader framebufferShader;
	Shader crosshairShader;
	Shader chunkMeshShader;
	Shader skyShader;

	// Sky
	Sun sun;
	Sun moon;

	// Chunk outlines for debugging
	ChunkDebug chunkDebug;

	// Hotbar & Inventory
	UIRenderer uiRenderer;

	// Framebuffer variables
	unsigned int framebuffer = 0;
	unsigned int textureColorBuffer = 0;
	unsigned int rbo = 0;
};