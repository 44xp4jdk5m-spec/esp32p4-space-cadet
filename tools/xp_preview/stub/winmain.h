#pragma once
class winmain
{
public:
	static constexpr const char* Version = "2.1.1 DEV (esp32p4)";
	static void new_game();
	static void pause(bool toggle = true);
};
