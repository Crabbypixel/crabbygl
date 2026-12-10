#include "rendering/ChunkMesh.h"
#include "rendering/Shader.h"

#include <glm/glm.hpp>

#include <algorithm>

// Attrib layout mirrors Vertex struct exactly — offsets auto-computed with offsetof().
void ChunkMesh::Upload(const std::vector<Vertex>& vertices) noexcept
{
    vertexCount = (int)vertices.size();
    if (vertexCount == 0) { valid = false; return; }

    // Real height range of the geometry: a tighter frustum box than the full 0..256 column.
    const auto [lo, hi] = std::minmax_element(vertices.begin(), vertices.end(), [](const Vertex& a, const Vertex& b) { return a.pos.y < b.pos.y; });
    minY = lo->pos.y;
    maxY = hi->pos.y;

    if (m_vao == 0)
    {
        glGenVertexArrays(1, &m_vao);
        glGenBuffers(1, &m_vbo);
    }

    glBindVertexArray(m_vao);
    glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
    glBufferData(GL_ARRAY_BUFFER, vertices.size() * sizeof(Vertex), vertices.data(), GL_DYNAMIC_DRAW);

    // 0: vertex pos (vec3).
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, pos));
    glEnableVertexAttribArray(0);

    // 1: UV (vec2), tile-local 0..N.
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, baseUV));
    glEnableVertexAttribArray(1);

	// 2: tileBase (uint8_t) - unsigned byte.
    glVertexAttribIPointer(2, 1, GL_UNSIGNED_BYTE, sizeof(Vertex), (void*)offsetof(Vertex, tileBase));
    glEnableVertexAttribArray(2);

    // 3: tileOverlay (uint8_t) — unsigned byte.
    glVertexAttribIPointer(3, 1, GL_UNSIGNED_BYTE, sizeof(Vertex), (void*)offsetof(Vertex, tileOverlay));
    glEnableVertexAttribArray(3);

	// 4: packed (uint8_t) - unsigned byte (3 bits normal, 1 bit useOverlay, 2 bits ao, 2 bits free).
    glVertexAttribIPointer(4, 1, GL_UNSIGNED_BYTE, sizeof(Vertex), (void*)offsetof(Vertex, packed));
    glEnableVertexAttribArray(4);

    // 5: light value (uint8_t) - unsigned byte (4 bits sunlight, 4 bits torchlight).
    glVertexAttribIPointer(5, 1, GL_UNSIGNED_BYTE, sizeof(Vertex), (void*)offsetof(Vertex, lightValue));
    glEnableVertexAttribArray(5);

    // 6: tint (4 × u8, normalized).
    glVertexAttribPointer(6, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex), (void*)offsetof(Vertex, tint));
    glEnableVertexAttribArray(6);

    glBindVertexArray(0);
    valid = true;
}

void ChunkMesh::Draw() const
{
    if (!valid || vertexCount == 0)
        return;

    glBindVertexArray(m_vao);
    glDrawArrays(GL_TRIANGLES, 0, vertexCount);
    glBindVertexArray(0);
}

void ChunkMesh::Destroy() noexcept
{
    if (m_vao) { glDeleteVertexArrays(1, &m_vao); m_vao= 0; }
    if (m_vbo) { glDeleteBuffers(1, &m_vbo);      m_vbo = 0; }
    valid = false;
}