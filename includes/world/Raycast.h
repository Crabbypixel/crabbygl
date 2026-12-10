// Raycast: DDA voxel traversal from the eye to the first targetable block (solid, cross or
// translucent, never water). Returns the block and the normal of the face that was hit.
#pragma once
#include <glm/glm.hpp>

class World;

struct RaycastHit
{
	bool hit = false;
	glm::ivec3 blockPos = glm::ivec3(0);
	glm::ivec3 normal = glm::ivec3(0);
};

RaycastHit RaycastDDA(const glm::vec3& origin, const glm::vec3& direction, const World& world, float maxDistance = 6.0f);