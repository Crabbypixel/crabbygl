// ChunkRenderer: the GPU side of the game. One ChunkMesh (opaque) + one water mesh per loaded chunk,
// the block atlas, frustum culling and draw order. Renderer thread only (it owns the GL context).
#pragma once
#include "rendering/ChunkMesh.h"
#include "rendering/Vertex.h"
#include "world/ChunkMap.h"				// IVec2Hash, MeshUploads

#include <glm/glm.hpp>
#include <array>
#include <cstddef>
#include <unordered_map>
#include <utility>
#include <vector>

class Shader;

struct Frustum
{
	std::array<glm::vec4, 6> planes{};

	void Extract(const glm::mat4& vp);
	bool ContainsAABB(const glm::vec3& min, const glm::vec3& max) const;
};

class ChunkRenderer
{
public:
	ChunkRenderer() = default;

	// Owns GL objects through its meshes, so never copy.
	ChunkRenderer(const ChunkRenderer&) = delete;
	ChunkRenderer& operator=(const ChunkRenderer&) = delete;

	// Load shader and texture file
	void SetChunkShader(Shader& shader);
	void LoadAtlasTexture(const char* path);

	// Empty meshes for a newly committed chunk, so a later Upload has somewhere to go.
	void AddChunk(glm::ivec2 coord);

	// ~ChunkMesh frees the GL buffers
	void RemoveChunk(glm::ivec2 coord);
	void Clear();

	// Meshes whose chunk was unloaded after they were built have no entry anymore and are dropped.
	void Upload(const MeshUploads& opaque, const MeshUploads& water);

	void Draw(const glm::mat4& proj, const glm::mat4& view);

	// GPU vertex buffers, for profiler.
	[[nodiscard]] size_t MeshBytes() const;

private:
	// Global world variables - meshes for all loaded chunks, chunk shader and atlas texture index.
	std::unordered_map<glm::ivec2, ChunkMesh, IVec2Hash> m_chunkMeshes;
	std::vector<std::pair<float, const ChunkMesh*>> m_drawList;			// visible opaque meshes, nearest first
	std::unordered_map<glm::ivec2, ChunkMesh, IVec2Hash> m_waterMeshes;
	std::vector<std::pair<float, const ChunkMesh*>> m_waterDrawList;
	Shader* m_chunkShader = nullptr;
	unsigned int m_atlasTexture = 0;

	// Frustum planes for frustum culling
	Frustum m_frustum;
};