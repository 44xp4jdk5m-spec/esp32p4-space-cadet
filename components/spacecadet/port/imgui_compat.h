#pragma once

#include <stdint.h>

/* Just enough of Dear ImGui's public types for the engine headers that still
 * carry ImGui-typed fields. No ImGui code is compiled or linked in this port;
 * all UI paths were replaced by panel-native drawing. */

typedef uint32_t ImU32;

struct ImVec2
{
	float x, y;
	ImVec2() : x(0), y(0) {}
	ImVec2(float _x, float _y) : x(_x), y(_y) {}
};

struct ImVec4
{
	float x, y, z, w;
	ImVec4() : x(0), y(0), z(0), w(0) {}
	ImVec4(float _x, float _y, float _z, float _w) : x(_x), y(_y), z(_z), w(_w) {}
};

#define IM_COL32(R, G, B, A) \
	(((ImU32)(A) << 24) | ((ImU32)(B) << 16) | ((ImU32)(G) << 8) | ((ImU32)(R)))

struct ImGuiContext;
struct ImGuiSettingsHandler;
struct ImGuiTextBuffer;
struct ImDrawData;
struct ImGuiIO;
