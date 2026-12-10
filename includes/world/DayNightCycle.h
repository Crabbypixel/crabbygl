// DayNightCycle: time of day (0..1) and everything derived from it. Sun and light direction, sky
// factor, zenith/horizon/sunset colors and star strength.
#pragma once
#include <glm/glm.hpp>
#include <cmath>

class DayNightCycle
{
public:
	float dayLengthSec = 600.0f;		// full cycle
	float time = 0.26f;					// 0 = midnight, 0.25 = sunrise, 0.5 noon, 0.75 = sunset
	bool paused = false;

	void Update(float dt);
	
	glm::vec3 LightDir() const;
	glm::vec3 SunDir() const;

	float SkyFactor() const;

	glm::vec3 ZenithColor() const;
	glm::vec3 HorizonColor() const;
	glm::vec4 SunsetColor() const;

	float CelestialAngle() const;
	float StarStrength() const;
};

