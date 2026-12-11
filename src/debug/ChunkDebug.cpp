#include "debug/ChunkDebug.h"
#include "world/Chunk.h"
#include "rendering/VertexArray.h"
#include "rendering/VertexBuffer.h"
#include "rendering/BufferLayout.h"

#include <vector>

void ChunkDebug::Init(const std::string& shaderFile)
{
    m_shader.Load(shaderFile);
    glUniformBlockBinding(m_shader.GetID(), glGetUniformBlockIndex(m_shader.GetID(), "Matrices"), 0);
}

void ChunkDebug::DrawChunkBoundary(const glm::vec3& playerPos)
{
    if (!visible) return;

    // Which chunk is player in?
    int cx = (int)std::floor(playerPos.x / CX);
    int cz = (int)std::floor(playerPos.z / CZ);

    float x0 = (float)(cx * CX);
    float x1 = x0 + CX;
    float z0 = (float)(cz * CZ);
    float z1 = z0 + CZ;
    float y0 = 0.0f;
    float y1 = (float)CY;

    float verts[] = {
        // Bottom face
        x0,y0,z0,  x1,y0,z0,
        x1,y0,z0,  x1,y0,z1,
        x1,y0,z1,  x0,y0,z1,
        x0,y0,z1,  x0,y0,z0,

        // Top face
        x0,y1,z0,  x1,y1,z0,
        x1,y1,z0,  x1,y1,z1,
        x1,y1,z1,  x0,y1,z1,
        x0,y1,z1,  x0,y1,z0,

        // Vertical edges
        x0,y0,z0,  x0,y1,z0,
        x1,y0,z0,  x1,y1,z0,
        x1,y0,z1,  x1,y1,z1,
        x0,y0,z1,  x0,y1,z1,
    };

    // Lazy init box VAO once
    if (m_boxVAO == 0)
    {
        glGenVertexArrays(1, &m_boxVAO);
        glGenBuffers(1, &m_boxVBO);
        glBindVertexArray(m_boxVAO);
        glBindBuffer(GL_ARRAY_BUFFER, m_boxVBO);
        glBufferData(GL_ARRAY_BUFFER, sizeof(verts), nullptr, GL_DYNAMIC_DRAW);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void*)0);
        glEnableVertexAttribArray(0);
        glBindVertexArray(0);
    }

    // Update verts every frame (player moves).
    glBindBuffer(GL_ARRAY_BUFFER, m_boxVBO);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(verts), verts);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    m_shader.Use();
    m_shader.SetVec4("uColor", glm::vec4(1.0f, 1.0f, 0.0f, 1.0f));

    glBindVertexArray(m_boxVAO);
    glLineWidth(2.0f);
    glDrawArrays(GL_LINES, 0, 24);
    glLineWidth(1.0f);
    glBindVertexArray(0);
}

ChunkDebug::~ChunkDebug()
{
    if (m_boxVAO) glDeleteVertexArrays(1, &m_boxVAO);
    if (m_boxVBO) glDeleteBuffers(1, &m_boxVBO);
}