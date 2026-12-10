#include "rendering/Renderer.h"

#include "game/Game.h"
#include "models/VertexData.h"
#include "world/BlockRegistry.h"
#include "world/DayNightCycle.h"
#include "player/Inventory.h"

#include <glm/gtc/matrix_transform.hpp>

#include <stdexcept>

Renderer::Renderer(int screenWidth, int screenHeight, unsigned int& uboMatrices)
	: m_screenWidth(screenWidth), m_screenHeight(screenHeight)
{
	// Axes
	axesVAO.Generate();
	axesVBO.Generate(3);		// 3 floats per vertex
	axesVBO.SetBuffer(sizeof(line_vertices), (const void*)line_vertices);
	axesLayout.SetBufferLayout(axesVAO, axesVBO, 3, BufferType::FLOAT);
	axesShader.Load("assets/shaders/Line.glsl");

	// Quad
	quadVAO.Generate();
	quadVBO.Generate(4);		// 4 floats per vertex
	quadVBO.SetBuffer(sizeof(quadVertices), (const void*)quadVertices);
	quadLayout.SetBufferLayout(quadVAO, quadVBO, 2, BufferType::FLOAT);			// 2 for NDC vertices
	quadLayout.SetBufferLayout(quadVAO, quadVBO, 2, BufferType::FLOAT);			// 2 for texture coords

	// Crosshair
	crosshairVAO.Generate();
	crosshairVBO.Generate(2);	// 2 floats per vertex
	crosshairVBO.SetBuffer(sizeof(crosshairVertices), (const void*)crosshairVertices);
	crosshairLayout.SetBufferLayout(crosshairVAO, crosshairVBO, 2, BufferType::FLOAT);	// 2 for positions (NDC)
	crosshairShader.Load("assets/shaders/Crosshair.glsl");

	// Chunk boundaries
	chunkDebug.Init("assets/shaders/ChunkDebug.glsl");

	// UI Renderer
	uiRenderer.Init(screenWidth, screenHeight);
	uiRenderer.LoadIcons("assets/textures/icons.png");
	uiRenderer.LoadASCII("assets/textures/ascii.png");

	// ----- World ------------------------------------------------
	chunkMeshShader.Load("assets/shaders/ChunkMesh.glsl");

	// ----- Sky, Sun & Moon ------------------------------------------------
	sun.Init("assets/shaders/Sun.glsl");
	moon.Init("assets/shaders/Sun.glsl");
	skyShader.Load("assets/shaders/Sky.glsl");

	moon.size = 20.0f;
	moon.coreColor = glm::vec3(0.85f, 0.88f, 0.95f);	// pale blue-white
	moon.color = glm::vec3(0.6f, 0.65f, 0.8f);			// cool halo
	moon.haloStrength = 0.08f;

	// ----- Shaders ------------------------------------------------
	InitShaders();

	{
		// ----- Framebuffers ------------------------------------------------
		// Generate and bind the framebuffer
		framebufferShader.Load("assets/shaders/Framebuffer.glsl");

		// Generate and bind the framebuffer
		glGenFramebuffers(1, &framebuffer);
		glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);

		// Create a texture attachment for color attachment.
		glGenTextures(1, &textureColorBuffer);
		glBindTexture(GL_TEXTURE_2D, textureColorBuffer);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, screenWidth, screenHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glBindTexture(GL_TEXTURE_2D, 0);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textureColorBuffer, 0);			// finally attach the texture attachment to the currently bound framebuffer as color attachment

		// Create a renderbuffer object for depth and stencil attachments (as we won't be sampling these, renderbuffer is a better choice).
		glGenRenderbuffers(1, &rbo);
		glBindRenderbuffer(GL_RENDERBUFFER, rbo);
		glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, screenWidth, screenHeight);
		glBindRenderbuffer(GL_RENDERBUFFER, 0);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, rbo);				// finally attach the renderbuffer to the currently bound framebuffer as depth & stencil attachment

		// Check if the custom framebuffer is complete.
		if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
			throw std::runtime_error("Framebuffer is not complete");

		// Bind back to the default framebuffer.
		glBindFramebuffer(GL_FRAMEBUFFER, 0);

		// ------------------------------------------------------

		// ----- UBOs ------------------------------------------------
		// UBO: view/projection uploaded once per frame, shared by every shader.
		// Bind "Matrices" uniform to binding index 0 in every shader.
		glUniformBlockBinding(axesShader.GetID(), glGetUniformBlockIndex(axesShader.GetID(), "Matrices"), 0);
		glUniformBlockBinding(chunkMeshShader.GetID(), glGetUniformBlockIndex(chunkMeshShader.GetID(), "Matrices"), 0);

		// Same for the other side
		glGenBuffers(1, &uboMatrices);
		glBindBuffer(GL_UNIFORM_BUFFER, uboMatrices);
		glBufferData(GL_UNIFORM_BUFFER, 2 * sizeof(glm::mat4), nullptr, GL_DYNAMIC_DRAW);	// rewritten every frame
		glBindBuffer(GL_UNIFORM_BUFFER, 0);

		glBindBufferBase(GL_UNIFORM_BUFFER, 0, uboMatrices);
		// ------------------------------------------------------
	}

	// Enable transparency
	glEnable(GL_BLEND);
}

Renderer::~Renderer()
{
	// The shaders, VAOs, VBOs, sun, moon, chunk borders and UI delete their own GL objects right after this.
	glDeleteFramebuffers(1, &framebuffer);
	glDeleteRenderbuffers(1, &rbo);
	glDeleteTextures(1, &textureColorBuffer);
}

void Renderer::InitShaders()
{
	chunkMeshShader.Use();

	// Fixed straight-down light: the day/night cycle only changes u_skyFactor, so faces keep the same shading all day.
	chunkMeshShader.SetVec3("u_lightDir", glm::vec3(0.0f, -1.0f, 0.0f));
	chunkMeshShader.SetVec3("u_ambient", glm::vec3(0.45f));
	chunkMeshShader.SetVec3("u_diffuse", glm::vec3(0.6f));
}

void Renderer::BeginFramebuffer(const DayNightCycle& dayCycle)
{
	// Bind to the custom framebuffer
	glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);

	// Clear colorbuffer
	const glm::vec3 horizon = dayCycle.HorizonColor();
	glClearColor(horizon.r, horizon.g, horizon.b, 1.0f);

	// Clear depthbuffer and stencilbuffer
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

	// Use the depth buffer
	glEnable(GL_DEPTH_TEST);
	glDepthMask(GL_TRUE);
}

void Renderer::DrawWorld(Game& game, Camera& camera, const glm::mat4& projection)
{
	const RaycastHit& hit = game.GetHit();
	const DayNightCycle& dayCycle = game.GetDayCycle();
	World& world = game.GetWorld();

	// Highlight targeted block
	chunkMeshShader.Use();
	if (hit.hit)
	{
		chunkMeshShader.SetBool("u_isSelected", true);
		chunkMeshShader.SetIvec3("u_selectedBlock", hit.blockPos);
	}
	else
		chunkMeshShader.SetBool("u_isSelected", false);

	// Toggle AO
	chunkMeshShader.SetBool("u_isAOEnabled", isAOEnabled);

	// Toggle Fog
	chunkMeshShader.SetBool("u_isFogEnabled", isFogEnabled);

	// ----- Sky ------------------------------------------------
	// Day/night: per-frame uniforms only, world/lighting state untouched.
	chunkMeshShader.SetFloat("u_skyFactor", dayCycle.SkyFactor());
	chunkMeshShader.SetFloat("u_minLight", minLight);

	// Fog
	const float fogEnd = glm::max(static_cast<float>(world.GetViewDist() * CX - 24), 8.0f);
	chunkMeshShader.SetVec3("u_cameraPos", camera.position);
	chunkMeshShader.SetFloat("u_fogEnd", fogEnd);
	chunkMeshShader.SetFloat("u_fogStart", fogEnd * 0.7f);
	chunkMeshShader.SetVec3("u_zenithColor", dayCycle.ZenithColor());
	chunkMeshShader.SetVec3("u_horizonColor", dayCycle.HorizonColor());
	chunkMeshShader.SetVec3("u_sunDir", dayCycle.SunDir());
	chunkMeshShader.SetVec4("u_sunsetColor", dayCycle.SunsetColor());

	// Sky gradient + sunset fan
	{
		// This converts camera space coords containing rotation but no translation.
		const glm::mat4 skyView = glm::mat4(glm::mat3(camera.GetLookAt()));

		glDisable(GL_DEPTH_TEST);
		glDepthMask(GL_FALSE);

		skyShader.Use();
		skyShader.SetMat4("uInvViewProj", glm::inverse(projection * skyView));
		skyShader.SetVec3("uZenithColor", dayCycle.ZenithColor());
		skyShader.SetVec3("uHorizonColor", dayCycle.HorizonColor());
		skyShader.SetVec3("uSunDir", dayCycle.SunDir());
		skyShader.SetVec4("uSunsetColor", dayCycle.SunsetColor());
		skyShader.SetFloat("uSkyAngle", dayCycle.CelestialAngle());
		skyShader.SetFloat("uStarStrength", dayCycle.StarStrength());

		quadVAO.Bind();
		glDrawArrays(GL_TRIANGLES, 0, 6);

		glDepthMask(GL_TRUE);
		glEnable(GL_DEPTH_TEST);
	}

	// Draw sun & moon
	sun.Draw(camera.position, -dayCycle.SunDir());
	moon.Draw(camera.position, dayCycle.SunDir());		// draw opposite of sun

	// Draw world
#ifndef __EMSCRIPTEN__
	// WebGL2 has no glPolygonMode: wireframe toggle is desktop-only (debug feature).
	glPolygonMode(GL_FRONT_AND_BACK, shouldDrawAsWireframe ? GL_LINE : GL_FILL);
#endif
	world.DrawAll(projection, camera.GetLookAt());
#ifndef __EMSCRIPTEN__
	glPolygonMode(GL_FRONT_AND_BACK, GL_FILL); // restore for UI/other draws
#endif

	// Draw chunk boundaries if enabled
	chunkDebug.DrawChunkBoundary(camera.position);

	// Coordinate axis
	RenderAxis();
}

void Renderer::BeginUI(const Inventory& inventory)
{
	// Disable writing & using the depth buffer.
	glDisable(GL_DEPTH_TEST);
	glDepthMask(GL_FALSE);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

	// Crosshair
	RenderCrosshair();

	// Hotbar
	uiRenderer.DrawHotbar();

	// Hotbar icons
	uiRenderer.DrawHotbarIcons(inventory);

	// Hotbar selector
	uiRenderer.DrawHotbarCursor(inventory.GetHotbarIndex());
}

void Renderer::DrawInventory(const Inventory& inventory, float mouseX, float mouseY)
{
	// Draw inventory screen
	uiRenderer.DrawInventory();

	// Draw items
	uiRenderer.DrawInventoryIcons(inventory);

	// Get inventory slot under mouse cursor.
	int inventoryMouseHoverIndex = UIRenderer::GetMouseInventorySlot(mouseX, mouseY);
	if (inventoryMouseHoverIndex != -1)
	{
		glm::vec2 highlightPos = uiRenderer.GetInventorySlotPos(inventoryMouseHoverIndex);

		// Highlight the slot under the mouse cursor.
		uiRenderer.DrawHighlightRect(highlightPos.x, highlightPos.y, 32, 32, glm::vec4(0.7f, 0.7f, 0.7f, 0.6f));
	}

	// Draw held item above all
	uiRenderer.DrawHeldItem(inventory, mouseX, mouseY);
}

void Renderer::EndFramebuffer()
{
	// Write and use the depth buffer.
	glDepthMask(GL_TRUE);
	glEnable(GL_DEPTH_TEST);
	glDisable(GL_BLEND);

	// Bind back to the default framebuffer & draw quad keeping the texture rendered in the custom framebuffer bound.
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

	quadVAO.Bind();
	framebufferShader.Use();
	framebufferShader.SetInt("uScreenTexture", 0);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, textureColorBuffer);

	glDrawArrays(GL_TRIANGLES, 0, 6);
}

void Renderer::RenderAxis()
{
	axesShader.Use();
	axesVAO.Bind();

	glm::mat4 model = glm::mat4(1.0f);
	model = glm::scale(model, glm::vec3(5.0f, 5.0f, 5.0f));
	axesShader.SetMat4("matModel", model);

	// Increase line width
	glLineWidth(2.0f);

	// Draw axes lines
	axesShader.SetVec3("uColor", 1.0f, 0.0f, 0.0f);
	glDrawArrays(GL_LINES, 0, 2);
	axesShader.SetVec3("uColor", 0.0f, 1.0f, 0.0f);
	glDrawArrays(GL_LINES, 2, 2);
	axesShader.SetVec3("uColor", 0.0f, 0.0f, 1.0f);
	glDrawArrays(GL_LINES, 4, 2);

	// Set line width back to normal.
	glLineWidth(1.0f);
}

void Renderer::RenderCrosshair()
{
	// No depth-test toggling here: BeginUI owns that state for the whole UI pass.
	glLineWidth(2.0f);

	crosshairShader.Use();
	crosshairVAO.Bind();
	crosshairShader.SetFloat("uAspect", static_cast<float>(m_screenWidth) / static_cast<float>(m_screenHeight));

	glDrawArrays(GL_LINES, 0, 4);

	glLineWidth(1.0f);
}