// stb_image is header-only everywhere else (UIRenderer): its implementation is compiled once, here.
#define STB_IMAGE_IMPLEMENTATION
#include "stb/stb_image.h"

#include "rendering/ChunkRenderer.h"
#include "rendering/Shader.h"
#include "world/Chunk.h"

#include <algorithm>
#include <format>
#include <stdexcept>

// ----- Frustum Culling ------------------------------------------------
// Calculate planes.
void Frustum::Extract(const glm::mat4& vp)
{
    planes[0] = glm::vec4(vp[0][3] + vp[0][0], vp[1][3] + vp[1][0], vp[2][3] + vp[2][0], vp[3][3] + vp[3][0]); // left
    planes[1] = glm::vec4(vp[0][3] - vp[0][0], vp[1][3] - vp[1][0], vp[2][3] - vp[2][0], vp[3][3] - vp[3][0]); // right
    planes[2] = glm::vec4(vp[0][3] + vp[0][1], vp[1][3] + vp[1][1], vp[2][3] + vp[2][1], vp[3][3] + vp[3][1]); // bottom
    planes[3] = glm::vec4(vp[0][3] - vp[0][1], vp[1][3] - vp[1][1], vp[2][3] - vp[2][1], vp[3][3] - vp[3][1]); // top
    planes[4] = glm::vec4(vp[0][3] + vp[0][2], vp[1][3] + vp[1][2], vp[2][3] + vp[2][2], vp[3][3] + vp[3][2]); // near
    planes[5] = glm::vec4(vp[0][3] - vp[0][2], vp[1][3] - vp[1][2], vp[2][3] - vp[2][2], vp[3][3] - vp[3][2]); // far

    for (auto& p : planes)
        p /= glm::length(glm::vec3(p));
}

bool Frustum::ContainsAABB(const glm::vec3& minP, const glm::vec3& maxP) const
{
    for (const auto& plane : planes)
    {
        glm::vec3 pv = {
            plane.x >= 0 ? maxP.x : minP.x,
            plane.y >= 0 ? maxP.y : minP.y,
            plane.z >= 0 ? maxP.z : minP.z
        };

        if (glm::dot(glm::vec3(plane), pv) + plane.w < 0.0f)
            return false;
    }

    return true;
}

// ----- Textures ------------------------------------------------
void ChunkRenderer::SetChunkShader(Shader& shader)
{
    m_chunkShader = &shader;

    shader.Use();
    shader.SetInt("u_atlas", 1);   // single sampler, slot 1
}

void ChunkRenderer::LoadAtlasTexture(const char* path)
{
    int w, h, channels;
    unsigned char* data = stbi_load(path, &w, &h, &channels, 0);

    // Without the block atlas every chunk renders black: making the game unplayable.
    if (!data)
        throw std::runtime_error(std::format("Block atlas load failed: {}", path));

    unsigned int id;
    glGenTextures(1, &id);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, id);

    GLenum fmt = (channels == 4) ? GL_RGBA : GL_RGB;
    glTexImage2D(GL_TEXTURE_2D, 0, fmt, w, h, 0, fmt, GL_UNSIGNED_BYTE, data);
    glGenerateMipmap(GL_TEXTURE_2D);

    // Nearest-neighbor keeps pixel art crisp
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 2);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    stbi_image_free(data);

    m_atlasTexture = id;
}

void ChunkRenderer::AddChunk(glm::ivec2 coord)
{
    m_chunkMeshes.try_emplace(coord);       // default construct mesh for this chunk
    m_waterMeshes.try_emplace(coord);
}

void ChunkRenderer::RemoveChunk(glm::ivec2 coord)
{
    // erase alone: ~ChunkMesh calls Destroy() and operator[] would first create a mesh that isn't there.
    m_chunkMeshes.erase(coord);
    m_waterMeshes.erase(coord);
}

void ChunkRenderer::Clear()
{
    m_chunkMeshes.clear();
    m_waterMeshes.clear();
}

void ChunkRenderer::Upload(const MeshUploads& opaque, const MeshUploads& water)
{
    // Upload meshes to GPU
    // Non-water pass
    for (auto& [coord, verts] : opaque)
    {
        auto it = m_chunkMeshes.find(coord);
        if (it != m_chunkMeshes.end())
            it->second.Upload(verts);
    }

    // Water pass
    for (auto& [coord, verts] : water)
    {
        auto it = m_waterMeshes.find(coord);
        if (it != m_waterMeshes.end())
            it->second.Upload(verts);
    }
}

void ChunkRenderer::Draw(const glm::mat4& proj, const glm::mat4& view)
{
    if (!m_chunkShader)
        return;

    m_chunkShader->Use();

    // Bind textures once — shared across all chunk draw calls.
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, m_atlasTexture);

    // Extract frustum planes
    m_frustum.Extract(proj * view);

    const glm::vec3 camPos = glm::vec3(glm::inverse(view)[3]);

    // Horizontal distance from the camera to a chunk's centre, squared.
    const auto distSq = [&](glm::ivec2 chunkPos)
        {
            const glm::vec2 center = { chunkPos.x * CX + CX * 0.5f, chunkPos.y * CZ + CZ * 0.5f };
            const glm::vec2 d = center - glm::vec2(camPos.x, camPos.z);
            return glm::dot(d, d);
        };

    // Visible chunks, nearest first: near terrain fills the depth buffer early, so hidden
    // pixels behind it fail the depth test before the fragment shader runs.
    m_drawList.clear();
    for (auto& [chunkPos, mesh] : m_chunkMeshes)
    {
        if (!mesh.valid)
            continue;

        // Box around the mesh's real height range, not the full 0..256 column.
        const glm::vec3 minP = { chunkPos.x * CX,      mesh.minY, chunkPos.y * CZ };
        const glm::vec3 maxP = { chunkPos.x * CX + CX, mesh.maxY, chunkPos.y * CZ + CZ };
        if (!m_frustum.ContainsAABB(minP, maxP))
            continue;

        m_drawList.push_back({ distSq(chunkPos), &mesh });
    }

    std::sort(m_drawList.begin(), m_drawList.end(),
        [](const auto& a, const auto& b) { return a.first < b.first; });

    for (const auto& [dist2, mesh] : m_drawList)
        mesh->Draw();

    glEnable(GL_BLEND);
    glDepthMask(GL_FALSE);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    // Since depth writes are off, blend order is now draw order: nearer water gets painted
    // over farther water. Per chunk sort is enough because water-water faces are culled.
    m_waterDrawList.clear();
    for (auto& [chunkPos, mesh] : m_waterMeshes)
    {
        if (!mesh.vertexCount)
            continue;

        const glm::vec3 minP = { chunkPos.x * CX,      mesh.minY, chunkPos.y * CZ };
        const glm::vec3 maxP = { chunkPos.x * CX + CX, mesh.maxY, chunkPos.y * CZ + CZ };

        if (!m_frustum.ContainsAABB(minP, maxP))
            continue;

        m_waterDrawList.push_back({ distSq(chunkPos), &mesh });
    }

    std::sort(m_waterDrawList.begin(), m_waterDrawList.end(),
        [](const auto& a, const auto& b) { return a.first > b.first; });

    for (const auto& [dist2, mesh] : m_waterDrawList)
        mesh->Draw();

    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
}

size_t ChunkRenderer::MeshBytes() const
{
    size_t bytes = 0;
    for (const auto& [_, mesh] : m_chunkMeshes)
        bytes += static_cast<size_t>(mesh.vertexCount) * sizeof(Vertex);
    
    for (const auto& [_, mesh] : m_waterMeshes)
        bytes += static_cast<size_t>(mesh.vertexCount) * sizeof(Vertex);

    return bytes;
}