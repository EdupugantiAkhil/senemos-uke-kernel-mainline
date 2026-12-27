// SPDX-License-Identifier: GPL-2.0-only
// Optional motion refinement for packed input. The hardware homography
// predicts reference coordinates for each point in the current picture.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <vector>

namespace eva {
struct Translation {
	int dx, dy;
	int support, matches;
};

struct MotionPoint { int x, y, dx, dy; };
struct SparseFlow {
	static constexpr int cols = 8, rows = 6;
	std::array<MotionPoint, cols * rows> points{};
	int count = 0;
};

namespace detail {
inline std::optional<Translation> estimate(const std::vector<unsigned char> &frames,
					  int width, int height, const double (&h)[9],
					  SparseFlow *flow)
{
	constexpr int radius = 6, side = 2 * radius + 1;
	constexpr int half = 8, samples = 16 * 8;
	constexpr int cols = SparseFlow::cols, rows = SparseFlow::rows;
	if (width < 640 || width > 3840 || height < 480 || height > 2160 ||
	    frames.size() != size_t(width * height * 3))
		return {};
	const auto first = frames.data();
	const auto second = first + frames.size() / 2;
	auto inside = [&](int x, int y, int margin) {
		return x >= half + margin && x <= width - half - margin &&
		       y >= half + margin && y <= height - half - margin;
	};
	auto predict = [&](int x, int y, int &dx, int &dy) {
		double z = h[6] * x + h[7] * y + h[8];
		if (!std::isfinite(z) || std::abs(z) <= 1e-12)
			return false;
		double u = (h[0] * x + h[1] * y + h[2]) / z;
		double v = (h[3] * x + h[4] * y + h[5]) / z;
		if (!(u >= 0 && u < width && v >= 0 && v < height))
			return false;
		dx = int(std::round(u)) - x;
		dy = int(std::round(v)) - y;
		return true;
	};
	// Constant cost across all four frame sizes. Each sampled row is
	// contiguous and can be vectorized without touching the UV plane.
	auto sad = [&](int x, int y, int dx, int dy) {
		int sum = 0;
		for (int j = -half; j < half; j += 2) {
			int p = (y + j) * width + x - half;
			int q = p + dy * width + dx;
			for (int i = 0; i < 2 * half; i++)
				sum += std::abs(second[p + i] - first[q + i]);
		}
		return sum;
	};
	// x,y are always in the current frame. For the reverse check keep
	// the matched reference patch fixed and move the current patch.
	auto search = [&](int x, int y, int &dx, int &dy, bool reverse) {
		std::array<int, side * side> cost;
		for (int j = 0; j < side; j++) {
			for (int i = 0; i < side; i++) {
				int u = i - radius, v = j - radius;
				cost[j * side + i] = reverse ?
					sad(x + u, y + v, dx - u, dy - v) :
					sad(x, y, dx + u, dy + v);
			}
		}
		const auto best = std::min_element(cost.begin(), cost.end());
		int index = int(best - cost.begin());
		int u = index % side, v = index / side;
		if (!u || u == side - 1 || !v || v == side - 1 || *best > samples * 32)
			return false;
		for (int i = 0; i < side * side; i++)
			if ((std::abs(i % side - u) > 2 || std::abs(i / side - v) > 2) &&
			    cost[i] < *best + samples * 2)
				return false;
		if (reverse)
			return std::abs(u - radius) <= 1 && std::abs(v - radius) <= 1;
		dx += u - radius;
		dy += v - radius;
		return true;
	};
	struct Match { int x, y, dx, dy; };
	std::array<Match, cols * rows> matches{};
	int n = 0;
	for (int row = 0; row < rows; row++) {
		for (int col = 0; col < cols; col++) {
			int x = width * (2 * col + 1) / (2 * cols);
			int y = height * (2 * row + 1) / (2 * rows);
			int dx, dy;
			if (!predict(x, y, dx, dy) || !inside(x + dx, y + dy, radius) ||
			    !search(x, y, dx, dy, false))
				continue;
			if (flow) {
				if (inside(x, y, radius) && search(x, y, dx, dy, true))
					flow->points[flow->count++] = {x, y, dx, dy};
			} else {
				matches[n++] = {col, row, dx, dy};
			}
		}
	}
	if (flow || n < cols * rows / 4)
		return {};
	auto median = [&](int Match::*field) {
		std::array<int, cols * rows> values;
		for (int i = 0; i < n; i++)
			values[i] = matches[i].*field;
		std::nth_element(values.begin(), values.begin() + n / 2, values.begin() + n);
		return values[n / 2];
	};
	int dx = median(&Match::dx), dy = median(&Match::dy);
	int support = 0, min_x = cols, max_x = 0, min_y = rows, max_y = 0;
	for (int i = 0; i < n; i++) {
		const auto &m = matches[i];
		if (std::abs(m.dx - dx) > 1 || std::abs(m.dy - dy) > 1)
			continue;
		min_x = std::min(min_x, m.x);
		max_x = std::max(max_x, m.x);
		min_y = std::min(min_y, m.y);
		max_y = std::max(max_y, m.y);
		support++;
	}
	if (3 * support < 2 * n || max_x - min_x < 2 || max_y - min_y < 2)
		return {};
	// Interleave a disjoint validation grid. Do not substitute a translation
	// if it increases the error against the original warp or no movement.
	int checked = 0, fit = 0, initial = 0, identity = 0;
	for (int row = 1; row < rows; row++) {
		for (int col = 1; col < cols; col++) {
			int x = col * width / cols, y = row * height / rows, u, v;
			if (!predict(x, y, u, v) || !inside(x + u, y + v, 0) ||
			    !inside(x + dx, y + dy, 0))
				continue;
			fit += sad(x, y, dx, dy);
			initial += sad(x, y, u, v);
			identity += sad(x, y, 0, 0);
			checked++;
		}
	}
	if (checked < (cols - 1) * (rows - 1) * 2 / 3 || fit > std::min(initial, identity))
		return {};
	return Translation{dx, dy, support, n};
}
} // namespace detail

inline std::optional<Translation> translation(const std::vector<unsigned char> &frames,
					    int width, int height, const double (&h)[9])
{
	return detail::estimate(frames, width, height, h, nullptr);
}

inline SparseFlow sparse_flow(const std::vector<unsigned char> &frames,
			      int width, int height, const double (&h)[9])
{
	SparseFlow flow;
	detail::estimate(frames, width, height, h, &flow);
	return flow;
}
} // namespace eva
