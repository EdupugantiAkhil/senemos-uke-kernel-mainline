// SPDX-License-Identifier: GPL-2.0-only
// Exercise the client with synthetic images, no camera or hardware access.
#include "../../tests/media/eva-translation.hpp"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <utility>
#include <vector>

static std::vector<unsigned char> images(int w, int h, int dx, int dy, bool split = false)
{
	std::vector<unsigned char> pair(w * h * 3, 128);
	uint32_t s = 123;
	for (int i = 0; i < w * h; i++) {
		s ^= s << 13;
		s ^= s >> 17;
		s ^= s << 5;
		pair[i] = 16 + s % 220;
	}
	auto current = pair.data() + w * h * 3 / 2;
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			int u = x + ((split && x < w / 2) ? -dx : dx);
			if (u >= 0 && u < w && y + dy >= 0 && y + dy < h)
				current[y * w + x] = pair[(y + dy) * w + u];
		}
	}
	return pair;
}

int main(int argc, char **)
{
	if (argc == 2) {
		auto pair = images(640, 480, -14, -10);
		return std::fwrite(pair.data(), 1, pair.size(), stdout) != pair.size();
	}
	for (auto size : {std::pair{640, 480}, {1280, 720}, {1920, 1080}, {3840, 2160}}) {
		const auto [w, h] = size;
		for (int dx : {-19, 0, 24}) {
			const int dy = dx / 2;
			const auto pair = images(w, h, dx, dy);
			double matrix[] = {1, 0, dx + 3., 0, 1, dy - 2., 0, 0, 1};
			auto fit = eva::translation(pair, w, h, matrix);
			assert(fit && fit->dx == dx && fit->dy == dy && fit->support >= 42 && fit->support == fit->matches);
			matrix[2] = dx + 6.;
			assert(!eva::translation(pair, w, h, matrix));
		}
	}
	double m[] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
	assert(!eva::translation(images(640, 480, 4, 0, true), 640, 480, m));
	// The training grid agrees on a translation, but the pixels on
	// the interleaved validation grid have not moved.
	auto mixed = images(640, 480, 3, -2);
	for (int y = 80; y < 480; y += 80) {
		for (int x = 80; x < 640; x += 80) {
			for (int row = -8; row < 8; row++) {
				auto p = mixed.begin() + (y + row) * 640 + x - 8;
				std::copy_n(p, 16, p + 460800);
			}
		}
	}
	assert(!eva::translation(mixed, 640, 480, m));
	auto pair = images(640, 480, 18, 14);
	assert(!eva::translation(pair, 640, 480, m));
	std::fill(pair.begin(), pair.end(), 128);
	assert(!eva::translation(pair, 640, 480, m));
	for (size_t i = 0; i < pair.size(); i++)
		pair[i] = (i % 4) * 60;
	assert(!eva::translation(pair, 640, 480, m));
	pair = images(640, 480, 0, 0);
	for (double bad : {1e300, -1e300, 10000.}) {
		m[2] = bad;
		assert(!eva::translation(pair, 640, 480, m));
	}
	m[2] = 0;
	m[8] = 0;
	assert(!eva::translation(pair, 640, 480, m));
	m[8] = 1;
	pair.pop_back();
	assert(!eva::translation(pair, 640, 480, m));
	std::puts("EVA translation: four geometries, biased seeds and rejection paths passed");
}
