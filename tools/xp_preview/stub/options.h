#pragma once

/* Host preview stub: mirrors the subset of engine/options.h used by the UI. */
enum class Menu1
{
	OnePlayer = 408,
	TwoPlayers = 409,
	ThreePlayers = 410,
	FourPlayers = 411,
	Sounds = 201,
	Music = 202,
};

struct PreviewBool { bool V; };
struct PreviewInt { int V; };

struct optionsStruct
{
	PreviewBool Sounds{ true };
	PreviewBool Music{ true };
	PreviewInt Players{ 1 };
};

class options
{
public:
	static optionsStruct Options;
	static void toggle(Menu1 id);
};
