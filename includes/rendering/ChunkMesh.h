// ChunkMesh: one VAO/VBO holding a chunk's built vertices. Upload replaces the data, Draw issues
// the draw call. Owns GL objects: renderer thread only.
#pragma once
#include "rendering/GL.h"
#include <vector>

#include "rendering/Vertex.h"

class ChunkMesh
{
public:
    ChunkMesh() = default;
	~ChunkMesh() noexcept { Destroy(); }

	// No copying or moving - OpenGL resources should be unique and not duplicated.
	ChunkMesh(const ChunkMesh&) = delete;
	ChunkMesh& operator=(const ChunkMesh&) = delete;

    void Upload(const std::vector<Vertex>& vertices) noexcept;
    void Draw() const;
    void Destroy() noexcept;

    int  vertexCount = 0;
    float minY = 0.0f, maxY = 0.0f;     // real height range of the mesh, for frustum culling
    bool valid = false;                 // has uploaded data?

private:
    unsigned int m_vao = 0;
    unsigned int m_vbo = 0;
};