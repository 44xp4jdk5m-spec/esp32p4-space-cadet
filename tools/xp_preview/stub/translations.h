#pragma once

/* Host preview stub: mirrors components/spacecadet/engine/translations.h */
enum class Msg : int
{
	Menu1_New_Game = 1,
	Menu1_About_Pinball,
	Menu1_High_Scores,
	Menu1_Exit,
	Menu1_Sounds,
	Menu1_Music,
	Menu1_Help_Topics,
	Menu1_Pause_Resume_Game,
	Menu1_Player_Controls,
	Menu1_1Player,
	Menu1_2Players,
	Menu1_3Players,
	Menu1_4Players,
	Menu1_Game,
	Menu1_Options,
	Menu1_Select_Players,
	Menu1_Help,
	Max
};

class translations
{
public:
	static const char* GetTranslation(Msg id);
};
