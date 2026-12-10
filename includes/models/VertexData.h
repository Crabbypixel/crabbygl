// VertexData: constant vertex arrays for the debug axes, the crosshair and the full-screen quad.
#pragma once

// inline constexpr: one definition program-wide even if several .cpp files include this header.

// Axes
inline constexpr float line_vertices[] = {
	0.0f, 0.0f, 0.0f,
	1.0f, 0.0f, 0.0f,

	0.0f, 0.0f, 0.0f,
	0.0f, 1.0f, 0.0f,

	0.0f, 0.0f, 0.0f,
	0.0f, 0.0f, 1.0f
};

// Crosshair
inline constexpr float crosshairVertices[] = {
	// Horizontal
	-0.012f,  0.0f,
	 0.012f,  0.0f,

	// Vertical
	 0.0f, -0.01f,
	 0.0f,  0.01f
};

// Vertex attributes for a quad that fills the entire screen in Normalized Device Coordinates.
inline constexpr float quadVertices[] = {
	// positions   // texCoords
	-1.0f,  1.0f,  0.0f, 1.0f,
	-1.0f, -1.0f,  0.0f, 0.0f,
	 1.0f, -1.0f,  1.0f, 0.0f,

	-1.0f,  1.0f,  0.0f, 1.0f,
	 1.0f, -1.0f,  1.0f, 0.0f,
	 1.0f,  1.0f,  1.0f, 1.0f
};

