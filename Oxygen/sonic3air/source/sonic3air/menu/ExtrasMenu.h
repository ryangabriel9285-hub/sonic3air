/*
*	Part of the Oxygen Engine / Sonic 3 A.I.R. software distribution.
*	Copyright (C) 2017-2026 by Eukaryot
*
*	Published under the GNU GPLv3 open source software license, see license.txt
*	or https://www.gnu.org/licenses/gpl-3.0.en.html
*/

#pragma once

#include "sonic3air/menu/GameMenuBase.h"
#include "oxygen/drawing/DrawerTexture.h"

class MenuBackground;


class ExtrasMenu : public GameMenuBase
{
public:
	ExtrasMenu(MenuBackground& menuBackground);
	~ExtrasMenu();

	virtual BaseState getBaseState() const override;
	virtual void setBaseState(BaseState baseState) override;
	virtual void onFadeIn() override;
	virtual bool canBeRemoved() override;

	virtual void initialize() override;
	virtual void deinitialize() override;
	virtual void keyboard(const rmx::KeyboardEvent& ev) override;
	virtual void update(float timeElapsed) override;
	virtual void render() override;

private:
	enum class State
	{
		INACTIVE,
		APPEAR,
		SHOW,
		FADE_TO_MENU,
		FADE_TO_GAME
	};

	enum class TextEditTarget
	{
		NONE,
		NICKNAME,
		ROOM_CODE,
		HOST_IP
	};

private:
	void startCompetitionMode();
	void startBlueSphere();
	void startLevelSelect();
	void rebuildMultiplayerTab();
	void handleMultiplayerAction(uint32 actionId);
	void openTextEditor(TextEditTarget target);
	void closeTextEditor(bool applyChanges);
	void updateTextEditor(float timeElapsed);
	void renderTextEditor(int anchorX, float alpha);
	void syncCredentialsToActiveSession();
	void goBack();

private:
	MenuBackground* mMenuBackground = nullptr;
	DrawerTexture mTailsYawning;

	GameMenuEntries mTabMenuEntries;
	struct Tab
	{
		enum Id
		{
			EXTRAS		 = 0,
			SECRETS		 = 1,
			ACHIEVEMENTS = 2,
			MULTIPLAYER  = 3
		};
		GameMenuEntries mMenuEntries;
	};
	Tab mTabs[4];
	size_t mActiveTab = 0;
	float mActiveTabAnimated = 0.0f;
	GameMenuEntries* mActiveMenu = &mTabMenuEntries;

	State mState = State::INACTIVE;
	GameMenuScrolling mScrolling;

	std::map<uint32, std::vector<std::string_view>> mDescriptionLinesCache;

	int mAchievementsCompleted = 0;
	int mRightPressCounter = 0;

	TextEditTarget mTextEditTarget = TextEditTarget::NONE;
	std::string mTextEditBuffer;
	int mEditRow = 0;
	int mEditCol = 0;
	bool mEditLowerCase = false;
	std::string mMpStatusText = "Aguardando acao";
};
