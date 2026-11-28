#include "debug/Profiler.h"

#include <algorithm>
#include <vector>

Stats ComputeStats(std::vector<float>& v)
{
	if (v.empty())
		return {};

	const int n = static_cast<int>(v.size());

	// Mean & Max
	float sum = 0.0f;
	float maxMs = v[0];
	for (int i = 0; i < n; i++)
	{
		sum += v[i];
		maxMs = std::max(maxMs, v[i]);
	}

	const float meanMs = sum / n;

	// Calculate pX ms
	std::sort(v.begin(), v.end());

	const int idx50 = static_cast<int>(0.50f * (n - 1));
	const int idx95 = static_cast<int>(0.95f * (n - 1));
	const int idx99 = static_cast<int>(0.99f * (n - 1));
	const int idx999 = static_cast<int>(0.999f * (n - 1));

	return { meanMs, maxMs, v[idx50], v[idx95], v[idx99], v[idx999], n };
}
