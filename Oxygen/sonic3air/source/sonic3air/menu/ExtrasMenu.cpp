/*
*	Part of the Oxygen Engine / Sonic 3 A.I.R. software distribution.
*	Copyright (C) 2017-2026 by Eukaryot
*
*	Published under the GNU GPLv3 open source software license, see license.txt
*	or https://www.gnu.org/licenses/gpl-3.0.en.html
*/

#include "sonic3air/pch.h"
#include "sonic3air/menu/ExtrasMenu.h"
#include "sonic3air/menu/GameApp.h"
#include "sonic3air/menu/MenuBackground.h"
#include "sonic3air/menu/SharedResources.h"
#include "sonic3air/Game.h"
#include "sonic3air/audio/AudioOut.h"
#include "sonic3air/data/SharedDatabase.h"

#include "oxygen/application/Configuration.h"
#include "oxygen/application/gameview/GameView.h"
#include "oxygen/application/input/InputManager.h"
#include "oxygen/engine/EngineMain.h"
#include "oxygen/helper/FileHelper.h"
#include "oxygen/helper/Utils.h"
#include "oxygen/network/netplay/NetplayManager.h"
#include "oxygen/network/netplay/NetplayHost.h"
#include "oxygen/network/netplay/NetplayClient.h"


namespace
{
	static constexpr int BACK = 0xffff;

	static constexpr uint32 MP_EDIT_NICK    = 0x2001;
	static constexpr uint32 MP_EDIT_ROOM    = 0x2002;
	static constexpr uint32 MP_EDIT_IP      = 0x2003;
	static constexpr uint32 MP_TOGGLE_MODE  = 0x2004;
	static constexpr uint32 MP_HOST_DIRECT  = 0x2010;
	static constexpr uint32 MP_JOIN_DIRECT  = 0x2011;
	static constexpr uint32 MP_HOST_SERVER  = 0x2012;
	static constexpr uint32 MP_JOIN_SERVER  = 0x2013;
	static constexpr uint32 MP_DISCONNECT   = 0x2014;

	static constexpr uint16 MP_DEFAULT_PORT = 28840;
	static constexpr size_t MP_MAX_NICK_LEN = 20;
	static constexpr size_t MP_MAX_ROOM_LEN = 20;
	static constexpr size_t MP_MAX_IP_LEN   = 15;

	// Persistent in memory while navigating menus
	static std::string sCustomNickname = "Player";
	static std::string sCustomRoomCode = "SALA-MP-01";
	static std::string sCustomHostIp   = "192.168.0.10";
	static bool sFreeRoamMode          = true;

	static const char* MP_GRID_UPPER[4] = {
		"ABCDEFGHIJ",
		"KLMNOPQRST",
		"UVWXYZ0123",
		"456789_-. "
	};
	static const char* MP_GRID_LOWER[4] = {
		"abcdefghij",
		"klmnopqrst",
		"uvwxyz0123",
		"456789_-. "
	};
	static const char* MP_ACTION_LABELS[5] = {
		"abc",
		"ESP",
		"APAGAR",
		"LIMPAR",
		"OK"
	};
	static const char* MP_IP_KEYS[3][4] = {
		{ "1", "2", "3", "4" },
		{ "5", "6", "7", "8" },
		{ "9", "0", ".", "APAGAR" }
	};
	static const char* MP_IP_ACTIONS[4] = {
		"127.0.0.1",
		"192.168.43.1",
		"LIMPAR",
		"OK"
	};

	std::string trimAsciiSpaces(const std::string& input)
	{
		size_t start = 0;
		while (start < input.size() && input[start] == ' ')
			++start;
		size_t end = input.size();
		while (end > start && input[end - 1] == ' ')
			--end;
		return input.substr(start, end - start);
	}

	bool isValidIPv4(const std::string& ip)
	{
		int parts = 0;
		size_t i = 0;
		while (i < ip.size())
		{
			if (parts >= 4)
				return false;
			int val = 0;
			int digits = 0;
			while (i < ip.size() && ip[i] >= '0' && ip[i] <= '9')
			{
				val = val * 10 + (ip[i] - '0');
				++digits;
				++i;
				if (digits > 3 || val > 255)
					return false;
			}
			if (digits == 0)
				return false;
			++parts;
			if (i < ip.size())
			{
				if (ip[i] != '.')
					return false;
				++i;
				if (i == ip.size())
					return false;
			}
		}
		return (parts == 4);
	}

	bool showExtrasMenuTabContent(int tabIndex)
	{
		if (tabIndex == 2)
		{
			// Achievements are hidden if debug mode is active (but not for dev mode)
			if (!EngineMain::getDelegate().useDeveloperFeatures())
			{
				return (Game::instance().getSetting(SharedDatabase::Setting::SETTING_DEBUG_MODE, true) == 0);
			}
		}
		return true;
	}
}


ExtrasMenu::ExtrasMenu(MenuBackground& menuBackground) :
	mMenuBackground(&menuBackground)
{
	mScrolling.setVisibleAreaHeight(224 - 30);	// Do not count the 30 pixels of the tab title as scrolling area

	// Build up tab menu entries
	mTabMenuEntries.addEntry("", 0)
					.addOption("EXTRAS",	   Tab::Id::EXTRAS)
					.addOption("SECRETS",	   Tab::Id::SECRETS)
					.addOption("ACHIEVEMENTS", Tab::Id::ACHIEVEMENTS)
					.addOption("MULTIPLAYER",  Tab::Id::MULTIPLAYER);

	for (int i = 0; i < 4; ++i)
	{
		GameMenuEntries& entries = mTabs[i].mMenuEntries;
		entries.reserve(20);
		entries.addEntry();		// Dummy entry representing the title in menu navigation
	}

	// All tabs will be rebuilt in each "initialize"
}

ExtrasMenu::~ExtrasMenu()
{
}

GameMenuBase::BaseState ExtrasMenu::getBaseState() const
{
	switch (mState)
	{
		case State::APPEAR:		   return BaseState::FADE_IN;
		case State::SHOW:		   return BaseState::SHOW;
		case State::FADE_TO_MENU:  return BaseState::FADE_OUT;
		case State::FADE_TO_GAME:  return BaseState::FADE_OUT;
		default:				   return BaseState::INACTIVE;
	}
}

void ExtrasMenu::setBaseState(BaseState baseState)
{
	switch (baseState)
	{
		case BaseState::INACTIVE: mState = State::INACTIVE;  break;
		case BaseState::FADE_IN:  mState = State::APPEAR;  break;
		case BaseState::SHOW:	  mState = State::SHOW;  break;
		case BaseState::FADE_OUT: mState = State::FADE_TO_MENU;  break;
	}
}

void ExtrasMenu::onFadeIn()
{
	mState = State::APPEAR;

	// (Re)count completed achievements
	mAchievementsCompleted = 0;
	for (const SharedDatabase::Achievement& achievement : SharedDatabase::getAchievements())
	{
		if (PlayerProgress::instance().mAchievements.getAchievementState(achievement.mType) != 0)
			++mAchievementsCompleted;
	}

	// Rebuild extras, because extras from hidden secrets may have been added
	{
		GameMenuEntries& entries = mTabs[0].mMenuEntries;
		entries.resize(1);

		for (const SharedDatabase::Secret& secret : SharedDatabase::getSecrets())
		{
			if (!secret.mShownInMenu)
				continue;

			if (secret.mType == SharedDatabase::Secret::SECRET_COMPETITION_MODE ||
				secret.mType == SharedDatabase::Secret::SECRET_BLUE_SPHERE ||
				secret.mType == SharedDatabase::Secret::SECRET_LEVELSELECT)
			{
				if (PlayerProgress::instance().mUnlocks.isSecretUnlocked(secret.mType))
				{
					entries.addEntry(secret.mName, secret.mType);
				}
			}
		}

		entries.addEntry("Back", BACK);
	}

	// Rebuild secrets
	{
		GameMenuEntries& entries = mTabs[1].mMenuEntries;
		entries.resize(1);

		for (const SharedDatabase::Secret& secret : SharedDatabase::getSecrets())
		{
			if (!secret.mShownInMenu)
				continue;
			if (!secret.mSerialized)
				continue;
			if (secret.mHiddenUntilUnlocked && !PlayerProgress::instance().mUnlocks.isSecretUnlocked(secret.mType))
				continue;

			entries.addEntry(secret.mName, secret.mType);
		}

		entries.addEntry("Back", BACK);
	}

	// Rebuild achievements
	{
		GameMenuEntries& entries = mTabs[2].mMenuEntries;
		entries.resize(1);

		for (int pass = 0; pass < 2; ++pass)
		{
			for (const SharedDatabase::Achievement& achievement : SharedDatabase::getAchievements())
			{
				const bool isComplete = (PlayerProgress::instance().mAchievements.getAchievementState(achievement.mType) != 0);
				if (isComplete == (pass == 1))
				{
					entries.addEntry(achievement.mName, achievement.mType);
				}
			}
		}

		entries.addEntry("Back", BACK);
	}

	// Rebuild multiplayer tab
	rebuildMultiplayerTab();

	mMenuBackground->showPreview(false, false);
	mMenuBackground->startTransition(MenuBackground::Target::BLUE);

	for (size_t k = 0; k < 4; ++k)
	{
		for (size_t i = 0; i < mTabs[k].mMenuEntries.size(); ++i)
		{
			mTabs[k].mMenuEntries[i].mAnimation.mHighlight = 0.0f;
		}
	}

	AudioOut::instance().setMenuMusic(0x2f);
}

void ExtrasMenu::rebuildMultiplayerTab()
{
	GameMenuEntries& entries = mTabs[Tab::Id::MULTIPLAYER].mMenuEntries;
	const int prevSelected = entries.mSelectedEntryIndex;
	entries.resize(1);

	entries.addEntry("NICK: " + sCustomNickname, MP_EDIT_NICK);
	entries.addEntry("SALA: " + sCustomRoomCode, MP_EDIT_ROOM);
	entries.addEntry("IP HOST: " + sCustomHostIp, MP_EDIT_IP);
	entries.addEntry(sFreeRoamMode ? "MODO: CO-OP LIVRE" : "MODO: LOCKSTEP", MP_TOGGLE_MODE);
	entries.addEntry("CRIAR SALA (WI-FI / LAN)", MP_HOST_DIRECT);
	entries.addEntry("ENTRAR (WI-FI / IP)", MP_JOIN_DIRECT);
	entries.addEntry("CRIAR SALA (SERVIDOR)", MP_HOST_SERVER);
	entries.addEntry("ENTRAR (SERVIDOR)", MP_JOIN_SERVER);
	entries.addEntry("DESCONECTAR", MP_DISCONNECT);
	entries.addEntry("Back", BACK);

	if (prevSelected >= 0 && prevSelected < static_cast<int>(entries.size()))
		entries.mSelectedEntryIndex = prevSelected;
}

void ExtrasMenu::syncCredentialsToActiveSession()
{
	NetplayManager& netplay = NetplayManager::instance();
	if (NetplayHost* host = netplay.getNetplayHost())
	{
		host->setRoomCode(sCustomRoomCode);
		host->setLocalNickname(sCustomNickname);
		host->setFreeRoamMode(sFreeRoamMode);
	}
	if (NetplayClient* client = netplay.getNetplayClient())
	{
		client->setRoomCode(sCustomRoomCode);
		client->setLocalNickname(sCustomNickname);
		client->setFreeRoamMode(sFreeRoamMode);
	}
}

void ExtrasMenu::openTextEditor(TextEditTarget target)
{
	mTextEditTarget = target;
	mEditRow = 0;
	mEditCol = 0;
	mEditLowerCase = false;
	if (target == TextEditTarget::NICKNAME)
		mTextEditBuffer = sCustomNickname;
	else if (target == TextEditTarget::ROOM_CODE)
		mTextEditBuffer = sCustomRoomCode;
	else if (target == TextEditTarget::HOST_IP)
		mTextEditBuffer = sCustomHostIp;
	playMenuSound(0x5b);
}

void ExtrasMenu::closeTextEditor(bool applyChanges)
{
	if (applyChanges)
	{
		const std::string cleaned = trimAsciiSpaces(mTextEditBuffer);
		if (mTextEditTarget == TextEditTarget::NICKNAME)
		{
			sCustomNickname = cleaned.empty() ? "Player" : cleaned.substr(0, MP_MAX_NICK_LEN);
			mMpStatusText = "Nick salvo: " + sCustomNickname;
			syncCredentialsToActiveSession();
			playMenuSound(0x63);
		}
		else if (mTextEditTarget == TextEditTarget::ROOM_CODE)
		{
			sCustomRoomCode = cleaned.empty() ? "SALA-MP-01" : cleaned.substr(0, MP_MAX_ROOM_LEN);
			mMpStatusText = "Sala salva: " + sCustomRoomCode;
			syncCredentialsToActiveSession();
			playMenuSound(0x63);
		}
		else if (mTextEditTarget == TextEditTarget::HOST_IP)
		{
			if (isValidIPv4(cleaned))
			{
				sCustomHostIp = cleaned;
				mMpStatusText = "IP salvo: " + sCustomHostIp;
				playMenuSound(0x63);
			}
			else
			{
				mMpStatusText = "IP invalido (ex: 127.0.0.1)";
				playMenuSound(0xb2);
			}
		}
		rebuildMultiplayerTab();
	}
	else
	{
		playMenuSound(0xad);
	}
	mTextEditTarget = TextEditTarget::NONE;
}

void ExtrasMenu::updateTextEditor(float timeElapsed)
{
	(void)timeElapsed;
	const InputManager::ControllerScheme& keys = InputManager::instance().getController(0);

	if (keys.Back.justPressed() || keys.B.justPressed())
	{
		closeTextEditor(false);
		return;
	}

	if (mTextEditTarget == TextEditTarget::HOST_IP)
	{
		if (keys.Up.justPressedOrRepeat())
		{
			mEditRow = (mEditRow + 3) % 4;
			playMenuSound(0x5b);
		}
		else if (keys.Down.justPressedOrRepeat())
		{
			mEditRow = (mEditRow + 1) % 4;
			playMenuSound(0x5b);
		}
		else if (keys.Left.justPressedOrRepeat())
		{
			mEditCol = (mEditCol + 3) % 4;
			playMenuSound(0x5b);
		}
		else if (keys.Right.justPressedOrRepeat())
		{
			mEditCol = (mEditCol + 1) % 4;
			playMenuSound(0x5b);
		}

		if (keys.Start.justPressed() || keys.A.justPressed() || keys.X.justPressed())
		{
			if (mEditRow < 3)
			{
				if (mEditCol < 3)
				{
					if (mTextEditBuffer.size() < MP_MAX_IP_LEN)
					{
						mTextEditBuffer.push_back(MP_IP_KEYS[mEditRow][mEditCol][0]);
						playMenuSound(0x5b);
					}
					else
					{
						playMenuSound(0xb2);
					}
				}
				else
				{
					if (!mTextEditBuffer.empty())
						mTextEditBuffer.pop_back();
					playMenuSound(0xad);
				}
			}
			else
			{
				if (mEditCol == 0)
				{
					mTextEditBuffer = "127.0.0.1";
					playMenuSound(0x63);
				}
				else if (mEditCol == 1)
				{
					mTextEditBuffer = "192.168.43.1";
					playMenuSound(0x63);
				}
				else if (mEditCol == 2)
				{
					mTextEditBuffer.clear();
					playMenuSound(0xad);
				}
				else if (mEditCol == 3)
				{
					closeTextEditor(true);
				}
			}
		}
		return;
	}

	// Text editor for NICKNAME and ROOM_CODE
	const int rowCols = (mEditRow < 4) ? 10 : 5;
	if (keys.Up.justPressedOrRepeat())
	{
		const int prevRow = mEditRow;
		mEditRow = (mEditRow + 4) % 5;
		if (prevRow == 4 && mEditRow == 3)
			mEditCol = std::min(mEditCol * 2, 9);
		else if (prevRow < 4 && mEditRow == 4)
			mEditCol = std::min(mEditCol / 2, 4);
		playMenuSound(0x5b);
	}
	else if (keys.Down.justPressedOrRepeat())
	{
		const int prevRow = mEditRow;
		mEditRow = (mEditRow + 1) % 5;
		if (prevRow == 4 && mEditRow == 0)
			mEditCol = std::min(mEditCol * 2, 9);
		else if (prevRow == 3 && mEditRow == 4)
			mEditCol = std::min(mEditCol / 2, 4);
		playMenuSound(0x5b);
	}
	else if (keys.Left.justPressedOrRepeat())
	{
		mEditCol = (mEditCol + rowCols - 1) % rowCols;
		playMenuSound(0x5b);
	}
	else if (keys.Right.justPressedOrRepeat())
	{
		mEditCol = (mEditCol + 1) % rowCols;
		playMenuSound(0x5b);
	}

	if (keys.Start.justPressed() || keys.A.justPressed() || keys.X.justPressed())
	{
		const size_t maxLen = (mTextEditTarget == TextEditTarget::NICKNAME) ? MP_MAX_NICK_LEN : MP_MAX_ROOM_LEN;
		if (mEditRow < 4)
		{
			if (mTextEditBuffer.size() < maxLen)
			{
				const char ch = mEditLowerCase ? MP_GRID_LOWER[mEditRow][mEditCol] : MP_GRID_UPPER[mEditRow][mEditCol];
				mTextEditBuffer.push_back(ch);
				playMenuSound(0x5b);
			}
			else
			{
				playMenuSound(0xb2);
			}
		}
		else
		{
			if (mEditCol == 0)
			{
				mEditLowerCase = !mEditLowerCase;
				playMenuSound(0xb7);
			}
			else if (mEditCol == 1)
			{
				if (mTextEditBuffer.size() < maxLen)
				{
					mTextEditBuffer.push_back(' ');
					playMenuSound(0x5b);
				}
				else
				{
					playMenuSound(0xb2);
				}
			}
			else if (mEditCol == 2)
			{
				if (!mTextEditBuffer.empty())
					mTextEditBuffer.pop_back();
				playMenuSound(0xad);
			}
			else if (mEditCol == 3)
			{
				mTextEditBuffer.clear();
				playMenuSound(0xad);
			}
			else if (mEditCol == 4)
			{
				closeTextEditor(true);
			}
		}
	}
}

void ExtrasMenu::renderTextEditor(int anchorX, float alpha)
{
	Drawer& drawer = EngineMain::instance().getDrawer();

	// Dim background panel
	drawer.drawRect(Recti(anchorX - 186, 32, 372, 186), Color(0.04f, 0.08f, 0.18f, 0.94f * alpha));
	drawer.drawRect(Recti(anchorX - 186, 32, 372, 2), Color(0.35f, 0.7f, 1.0f, alpha));
	drawer.drawRect(Recti(anchorX - 186, 216, 372, 2), Color(0.35f, 0.7f, 1.0f, alpha));

	const char* title = "DIGITE SEU NICKNAME";
	if (mTextEditTarget == TextEditTarget::ROOM_CODE)
		title = "DIGITE O CODIGO DA SALA";
	else if (mTextEditTarget == TextEditTarget::HOST_IP)
		title = "DIGITE O IP DO HOST";
	drawer.printText(global::mSonicFontB, Recti(anchorX - 180, 38, 360, 12), title, 5, Color(0.6f, 0.85f, 1.0f, alpha));

	// Live input box with blinking cursor
	drawer.drawRect(Recti(anchorX - 170, 53, 340, 20), Color(0.0f, 0.0f, 0.0f, 0.85f * alpha));
	drawer.drawRect(Recti(anchorX - 170, 72, 340, 1), Color(1.0f, 0.9f, 0.25f, alpha));
	const bool showCursor = (std::fmod(FTX::getTime(), 0.8f) < 0.4f);
	const std::string displayValue = mTextEditBuffer + (showCursor ? "_" : "");
	drawer.printText(global::mOxyfontRegular, Recti(anchorX - 166, 58, 332, 12), displayValue, 5, Color(1.0f, 1.0f, 0.25f, alpha));

	if (mTextEditTarget == TextEditTarget::HOST_IP)
	{
		const int startX = anchorX - 168;
		const int startY = 82;
		const int cellW = 82;
		const int cellH = 24;
		for (int r = 0; r < 3; ++r)
		{
			for (int c = 0; c < 4; ++c)
			{
				const bool sel = (mEditRow == r && mEditCol == c);
				const int x = startX + c * (cellW + 2);
				const int y = startY + r * (cellH + 3);
				drawer.drawRect(Recti(x, y, cellW, cellH), sel ? Color(0.95f, 0.75f, 0.1f, alpha) : Color(0.14f, 0.22f, 0.38f, 0.9f * alpha));
				drawer.printText(global::mOxyfontRegular, Recti(x, y + 7, cellW, 12), MP_IP_KEYS[r][c], 5, sel ? Color(0.05f, 0.05f, 0.05f, alpha) : Color(1.0f, 1.0f, 1.0f, alpha));
			}
		}

		// Quick IP preset & action row
		const int actionY = startY + 3 * (cellH + 3) + 6;
		for (int c = 0; c < 4; ++c)
		{
			const bool sel = (mEditRow == 3 && mEditCol == c);
			const int x = startX + c * (cellW + 2);
			drawer.drawRect(Recti(x, actionY, cellW, 24), sel ? Color(0.2f, 0.85f, 0.35f, alpha) : (c == 3 ? Color(0.1f, 0.45f, 0.2f, alpha) : Color(0.18f, 0.26f, 0.46f, alpha)));
			drawer.printText(global::mOxyfontTiny, Recti(x, actionY + 8, cellW, 10), MP_IP_ACTIONS[c], 5, sel ? Color(0.05f, 0.05f, 0.05f, alpha) : Color(1.0f, 1.0f, 1.0f, alpha));
		}

		drawer.printText(global::mOxyfontTiny, Recti(anchorX - 180, 200, 360, 10), "A/X/Start: digitar  |  B: cancelar  |  Mesmo cel: 127.0.0.1", 5, Color(0.8f, 0.85f, 0.95f, alpha));
		return;
	}

	// Character grid (4 x 10) for Nickname / Room Code
	const int startX = anchorX - 170;
	const int startY = 81;
	const int cellW = 32;
	const int cellH = 20;
	for (int r = 0; r < 4; ++r)
	{
		for (int c = 0; c < 10; ++c)
		{
			const bool sel = (mEditRow == r && mEditCol == c);
			const int x = startX + c * (cellW + 2);
			const int y = startY + r * (cellH + 3);
			const char ch = mEditLowerCase ? MP_GRID_LOWER[r][c] : MP_GRID_UPPER[r][c];
			const std::string label = (ch == ' ') ? "ESP" : std::string(1, ch);
			drawer.drawRect(Recti(x, y, cellW, cellH), sel ? Color(0.95f, 0.75f, 0.1f, alpha) : Color(0.14f, 0.22f, 0.38f, 0.9f * alpha));
			drawer.printText(label.size() > 1 ? global::mOxyfontTiny : global::mOxyfontRegular, Recti(x, y + 5, cellW, 12), label, 5, sel ? Color(0.05f, 0.05f, 0.05f, alpha) : Color(1.0f, 1.0f, 1.0f, alpha));
		}
	}

	// Action row (5 buttons)
	const int actionY = startY + 4 * (cellH + 3) + 4;
	const int actionW = 66;
	for (int c = 0; c < 5; ++c)
	{
		const bool sel = (mEditRow == 4 && mEditCol == c);
		const int x = startX + c * (actionW + 2);
		const char* label = (c == 0) ? (mEditLowerCase ? "ABC" : "abc") : MP_ACTION_LABELS[c];
		drawer.drawRect(Recti(x, actionY, actionW, 20), sel ? Color(0.2f, 0.85f, 0.35f, alpha) : (c == 4 ? Color(0.1f, 0.45f, 0.2f, alpha) : Color(0.18f, 0.26f, 0.46f, alpha)));
		drawer.printText(global::mOxyfontTiny, Recti(x, actionY + 6, actionW, 10), label, 5, sel ? Color(0.05f, 0.05f, 0.05f, alpha) : Color(1.0f, 1.0f, 1.0f, alpha));
	}

	drawer.printText(global::mOxyfontTiny, Recti(anchorX - 180, 202, 360, 10), "A/X/Start: selecionar  |  B: cancelar  |  Escolha OK p/ salvar", 5, Color(0.8f, 0.85f, 0.95f, alpha));
}

void ExtrasMenu::handleMultiplayerAction(uint32 actionId)
{
	NetplayManager& netplay = NetplayManager::instance();
	const std::string roomCode = sCustomRoomCode;
	const std::string nickname = sCustomNickname;

	switch (actionId)
	{
		case MP_EDIT_NICK:
			openTextEditor(TextEditTarget::NICKNAME);
			break;

		case MP_EDIT_ROOM:
			openTextEditor(TextEditTarget::ROOM_CODE);
			break;

		case MP_EDIT_IP:
			openTextEditor(TextEditTarget::HOST_IP);
			break;

		case MP_TOGGLE_MODE:
			sFreeRoamMode = !sFreeRoamMode;
			syncCredentialsToActiveSession();
			mMpStatusText = sFreeRoamMode
				? "CO-OP LIVRE: escolha seu personagem!"
				: "LOCKSTEP: divide a tela do Player 1";
			rebuildMultiplayerTab();
			playMenuSound(0xb7);
			break;

		case MP_HOST_DIRECT:
		{
			if (netplay.setupAsHost(false, MP_DEFAULT_PORT))
			{
				if (NetplayHost* host = netplay.getNetplayHost())
				{
					host->setRoomCode(roomCode);
					host->setLocalNickname(nickname);
					host->setDirectLanMode(true);
					host->setFreeRoamMode(sFreeRoamMode);
				}
				mMpStatusText = "Host LAN porta " + std::to_string(MP_DEFAULT_PORT) + " aberta!";
				playMenuSound(0x63);
			}
			else
			{
				mMpStatusText = "Porta " + std::to_string(MP_DEFAULT_PORT) + " ocupada (ja tem host?)";
				playMenuSound(0xb2);
			}
			break;
		}

		case MP_JOIN_DIRECT:
		{
			const std::string targetIp = trimAsciiSpaces(sCustomHostIp);
			if (!isValidIPv4(targetIp))
			{
				mMpStatusText = "IP invalido! Edite IP HOST.";
				playMenuSound(0xb2);
				break;
			}
			netplay.startJoinDirect(targetIp, MP_DEFAULT_PORT);
			if (NetplayClient* client = netplay.getNetplayClient())
			{
				client->setRoomCode(roomCode);
				client->setLocalNickname(nickname);
				client->setFreeRoamMode(sFreeRoamMode);
				mMpStatusText = "Conectando em " + targetIp + ":" + std::to_string(MP_DEFAULT_PORT);
				playMenuSound(0x63);
			}
			else
			{
				mMpStatusText = "Erro ao abrir socket cliente";
				playMenuSound(0xb2);
			}
			break;
		}

		case MP_HOST_SERVER:
		{
			if (netplay.setupAsHost(false, MP_DEFAULT_PORT))
			{
				if (NetplayHost* host = netplay.getNetplayHost())
				{
					host->setRoomCode(roomCode);
					host->setLocalNickname(nickname);
					host->setFreeRoamMode(sFreeRoamMode);
					host->registerAtServer();
				}
				mMpStatusText = "Tentando servidor: " + roomCode;
				playMenuSound(0x63);
			}
			else
			{
				mMpStatusText = "Porta " + std::to_string(MP_DEFAULT_PORT) + " ocupada";
				playMenuSound(0xb2);
			}
			break;
		}

		case MP_JOIN_SERVER:
		{
			netplay.startJoinViaServer();
			if (NetplayClient* client = netplay.getNetplayClient())
			{
				client->setRoomCode(roomCode);
				client->setLocalNickname(nickname);
				client->setFreeRoamMode(sFreeRoamMode);
				mMpStatusText = "Tentando servidor: " + roomCode;
				playMenuSound(0x63);
			}
			else
			{
				mMpStatusText = "Erro ao iniciar cliente";
				playMenuSound(0xb2);
			}
			break;
		}

		case MP_DISCONNECT:
		{
			netplay.closeConnections();
			mMpStatusText = "Desconectado";
			playMenuSound(0xad);
			break;
		}

		case BACK:
		{
			goBack();
			break;
		}

		default:
			break;
	}
}

bool ExtrasMenu::canBeRemoved()
{
	return (mState == State::INACTIVE && mVisibility <= 0.0f);
}

void ExtrasMenu::initialize()
{
}

void ExtrasMenu::deinitialize()
{
}

void ExtrasMenu::keyboard(const rmx::KeyboardEvent& ev)
{
	(void)ev;
}

void ExtrasMenu::update(float timeElapsed)
{
	GameMenuBase::update(timeElapsed);

	// Ensure Netplay sockets & timeouts keep advancing while waiting inside Multiplayer menu (Lockstep only; CO-OP LIVRE pumps in GameApp::update)
	if (mActiveTab == Tab::Id::MULTIPLAYER)
	{
		NetplayManager& netplay = NetplayManager::instance();
		NetplayHost* host = netplay.getNetplayHost();
		NetplayClient* client = netplay.getNetplayClient();
		const bool freeRoamActive = (host != nullptr && host->isFreeRoamMode()) || (client != nullptr && client->isFreeRoamMode());
		if (!freeRoamActive)
		{
			const bool hostActiveWaiting = (host != nullptr && host->getHostState() != NetplayHost::HostState::GAME_RUNNING);
			const bool clientActiveWaiting = (client != nullptr && client->getState() != NetplayClient::State::GAME_RUNNING);
			if (hostActiveWaiting || clientActiveWaiting)
			{
				netplay.updateConnections(timeElapsed);
			}

			// Ensure GameView is faded in once Lockstep Netplay starts (prevents black screen on client)
			static bool sNetplayGameViewUnfaded = false;
			const bool netplayRunning = (host != nullptr && host->getHostState() == NetplayHost::HostState::GAME_RUNNING) ||
										(client != nullptr && client->getState() == NetplayClient::State::GAME_RUNNING);
			if (netplayRunning)
			{
				if (!sNetplayGameViewUnfaded)
				{
					GameApp::instance().getGameView().setFadedIn();
					sNetplayGameViewUnfaded = true;
				}
			}
			else
			{
				sNetplayGameViewUnfaded = false;
			}
		}
	}

	mActiveTabAnimated += clamp((float)mActiveTab - mActiveTabAnimated, -timeElapsed * 4.0f, timeElapsed * 4.0f);

	// Don't react to input during transitions
	if (mState == State::SHOW)
	{
		if (mTextEditTarget != TextEditTarget::NONE)
		{
			updateTextEditor(timeElapsed);
			return;
		}

		const InputManager::ControllerScheme& keys = InputManager::instance().getController(0);

		if (mActiveMenu == &mTabMenuEntries && (keys.Down.justPressedOrRepeat() || keys.Up.justPressedOrRepeat()) && showExtrasMenuTabContent((int)mActiveTab))
		{
			mActiveMenu = &mTabs[mActiveTab].mMenuEntries;
			mActiveMenu->mSelectedEntryIndex = 0;
		}

		const GameMenuEntries::UpdateResult result = mActiveMenu->update();
		if (result != GameMenuEntries::UpdateResult::NONE)
		{
			mRightPressCounter = 0;
			if (result == GameMenuEntries::UpdateResult::OPTION_CHANGED && mActiveMenu == &mTabMenuEntries)
			{
				mActiveTab = mTabMenuEntries[0].mSelectedIndex;
				playMenuSound(0xb7);
			}
			else
			{
				playMenuSound(0x5b);

				if (result == GameMenuEntries::UpdateResult::ENTRY_CHANGED && mActiveMenu != &mTabMenuEntries && mActiveMenu->mSelectedEntryIndex == 0)
				{
					mActiveMenu = &mTabMenuEntries;
				}
			}
		}

		enum class ButtonEffect
		{
			NONE,
			ACCEPT,
			BACK,
			RIGHT
		};
		const ButtonEffect buttonEffect = (keys.Start.justPressed() || keys.A.justPressed() || keys.X.justPressed()) ? ButtonEffect::ACCEPT :
										  (keys.Back.justPressed() || keys.B.justPressed()) ? ButtonEffect::BACK :
										   keys.Right.justPressed() ? ButtonEffect::RIGHT : ButtonEffect::NONE;

		if (buttonEffect != ButtonEffect::NONE)
		{
			if (buttonEffect == ButtonEffect::RIGHT)
			{
				if (mActiveTab == 1)
				{
					++mRightPressCounter;
					if (mRightPressCounter == 5)
					{
						const GameMenuEntry& selectedEntry = mTabs[mActiveTab].mMenuEntries.selected();
						if (!PlayerProgress::instance().mUnlocks.isSecretUnlocked(selectedEntry.mData))
						{
							// Removed Game::unlockSecret() for v26.03.28.0-stable compatibility
						}
					}
				}
			}
			else if (buttonEffect == ButtonEffect::BACK || mActiveMenu == &mTabMenuEntries)
			{
				goBack();
			}
			else
			{
				Tab& tab = mTabs[mActiveTab];
				const GameMenuEntry& selectedEntry = tab.mMenuEntries.selected();
				if (mActiveTab == Tab::Id::MULTIPLAYER)
				{
					handleMultiplayerAction(selectedEntry.mData);
				}
				else if (mActiveTab == 0 &&
					PlayerProgress::instance().mUnlocks.isSecretUnlocked(selectedEntry.mData) &&
					(selectedEntry.mData == SharedDatabase::Secret::SECRET_COMPETITION_MODE ||
					 selectedEntry.mData == SharedDatabase::Secret::SECRET_BLUE_SPHERE ||
					 selectedEntry.mData == SharedDatabase::Secret::SECRET_LEVELSELECT))
				{
					playMenuSound(0xaf);
					GameApp::instance().getGameView().startFadingOut();
					mState = State::FADE_TO_GAME;
				}
				else
				{
					goBack();
				}
			}
		}
	}

	// Update animation
	for (size_t k = 0; k < 4; ++k)
	{
		const float maxStep = timeElapsed * 10.0f;
		for (size_t i = 0; i < mTabs[k].mMenuEntries.size(); ++i)
		{
			const float target = ((int)i == mTabs[k].mMenuEntries.mSelectedEntryIndex && k == mActiveTab) ? 1.0f : 0.0f;
			mTabs[k].mMenuEntries[i].mAnimation.mHighlight += clamp(target - mTabs[k].mMenuEntries[i].mAnimation.mHighlight, -maxStep, maxStep);
		}
	}

	mScrolling.update(timeElapsed);

	if (mState == State::APPEAR)
	{
		if (updateFadeIn(timeElapsed * 6.0f))
		{
			mState = State::SHOW;
		}
	}
	else if (mState > State::SHOW)
	{
		if (updateFadeOut(timeElapsed * 4.0f))
		{
			if (mState == State::FADE_TO_GAME && mActiveTab == 0)
			{
				const GameMenuEntry& selectedEntry = mTabs[mActiveTab].mMenuEntries.selected();
				if (PlayerProgress::instance().mUnlocks.isSecretUnlocked(selectedEntry.mData))
				{
					switch (selectedEntry.mData)
					{
						case SharedDatabase::Secret::SECRET_COMPETITION_MODE:
							startCompetitionMode();
							break;

						case SharedDatabase::Secret::SECRET_BLUE_SPHERE:
							startBlueSphere();
							break;

						case SharedDatabase::Secret::SECRET_LEVELSELECT:
							startLevelSelect();
							break;
					}
				}
			}
			mState = State::INACTIVE;
		}
	}
}

void ExtrasMenu::render()
{
	GuiBase::render();

	Drawer& drawer = EngineMain::instance().getDrawer();

	int anchorX = 200;
	float alpha = 1.0f;
	if (mState != State::SHOW && mState != State::FADE_TO_GAME)
	{
		anchorX += roundToInt((1.0f - mVisibility) * 300.0f);
		alpha = mVisibility;
	}

	const int startY = 30 - mScrolling.getScrollOffsetYInt();

	drawer.pushScissor(Recti(0, 30, (int)mRect.width, (int)mRect.height - 30));

	const int minTabIndex = (int)std::floor(mActiveTabAnimated);
	const int maxTabIndex = (int)std::ceil(mActiveTabAnimated);

	for (int tabIndex = minTabIndex; tabIndex <= maxTabIndex; ++tabIndex)
	{
		const Tab& tab = mTabs[tabIndex];

		const float tabAlpha = alpha * (1.0f - std::fabs(tabIndex - mActiveTabAnimated));
		const int baseX = anchorX + roundToInt((tabIndex - mActiveTabAnimated) * 250);
		int py = startY + 12;
		int section = 0;

		if (!showExtrasMenuTabContent(tabIndex))
		{
			const char* text2 = EngineMain::getDelegate().useDeveloperFeatures() ? "because Dev Mode is active" : "because Debug Mode is active";
			drawer.printText(global::mSonicFontB, Vec2i(baseX, py + 22), "Achievements are locked", 5, Color(1.0f, 0.75f, 0.5f, alpha));
			drawer.printText(global::mSonicFontB, Vec2i(baseX, py + 35), text2, 5, Color(1.0f, 0.75f, 0.5f, alpha));

			if (mTailsYawning.getWidth() == 0)
			{
				FileHelper::loadTexture(mTailsYawning, L"data/images/menu/tails_yawning.png");
			}
			drawer.drawRect(Recti(baseX - mTailsYawning.getWidth() / 2, py + 50, mTailsYawning.getWidth(), mTailsYawning.getHeight()), mTailsYawning, Color(1.0f, 1.0f, 1.0f, alpha));

			mTabs[tabIndex].mMenuEntries.mSelectedEntryIndex = 0;
			continue;
		}

		if (tabIndex == Tab::Id::MULTIPLAYER)
		{
			NetplayManager& netplay = NetplayManager::instance();
			const NetplayHost* host = netplay.getNetplayHost();
			const NetplayClient* client = netplay.getNetplayClient();

			std::string liveStatus = mMpStatusText;
			std::string detailLine = sFreeRoamMode
				? "CO-OP LIVRE: escolha char e quebre monitores!"
				: "LOCKSTEP: Sonic/Tails/Knuckles sozinho | IP 127.0.0.1";

			if (host != nullptr)
			{
				const int clientCount = host->getConnectedClientCount();
				switch (host->getHostState())
				{
					case NetplayHost::HostState::NONE:
						if (host->isFreeRoamMode() && clientCount > 0)
							liveStatus = "Conectado! Volte (B) e escolha seu personagem!";
						else
							liveStatus = "Host LAN porta " + std::to_string(MP_DEFAULT_PORT) + ": aguardando...";
						break;
					case NetplayHost::HostState::CONNECT_TO_SERVER:
						liveStatus = "Host: conectando ao servidor...";
						break;
					case NetplayHost::HostState::REGISTERED:
						if (host->isFreeRoamMode() && clientCount > 0)
							liveStatus = "Conectado! Volte (B) e escolha seu personagem!";
						else
							liveStatus = "Host: aguardando jogadores";
						break;
					case NetplayHost::HostState::GAME_RUNNING:
						liveStatus = "Host: partida iniciada!";
						break;
					case NetplayHost::HostState::FAILED:
						liveStatus = host->getFailReason().empty() ? "Host: falha na conexao" : host->getFailReason();
						break;
					default:
						break;
				}
				detailLine = "Conectados: " + std::to_string(clientCount + 1) + "/4  |  " + (host->isFreeRoamMode() ? "CO-OP LIVRE" : "LOCKSTEP");
			}
			else if (client != nullptr)
			{
				const int secs = static_cast<int>(client->getConnectTimer());
				switch (client->getState())
				{
					case NetplayClient::State::CONNECT_TO_SERVER:
						liveStatus = "Servidor: conectando (" + std::to_string(secs) + "s)...";
						break;
					case NetplayClient::State::REGISTERED:
						liveStatus = "Servidor: procurando host...";
						break;
					case NetplayClient::State::CONNECT_TO_HOST:
						liveStatus = "Conectando em " + sCustomHostIp + " (" + std::to_string(secs) + "s)...";
						break;
					case NetplayClient::State::CONNECTED:
						liveStatus = client->isFreeRoamMode()
							? "Conectado! Volte (B) e escolha seu personagem!"
							: "Cliente: conectado ao host!";
						break;
					case NetplayClient::State::GAME_RUNNING:
						liveStatus = "Cliente: partida iniciada!";
						break;
					case NetplayClient::State::FAILED:
						liveStatus = client->getFailReason().empty() ? "Cliente: falha na conexao" : client->getFailReason();
						break;
					default:
						break;
				}
				detailLine = client->isFreeRoamMode()
					? ("CO-OP LIVRE  |  Sala: " + sCustomRoomCode)
					: ("Ping(f): " + std::to_string(client->getCurrentLatency()) + "  |  Sala: " + sCustomRoomCode);
			}

			drawer.printText(global::mSonicFontB, Vec2i(baseX, py + 4), "NETPLAY 4 JOGADORES", 5, Color(0.55f, 0.8f, 1.0f, tabAlpha));
			drawer.printText(global::mOxyfontTiny, Vec2i(baseX, py + 17), liveStatus, 5, Color(0.95f, 0.95f, 0.7f, tabAlpha));
			drawer.printText(global::mOxyfontTiny, Vec2i(baseX, py + 28), detailLine, 5, Color(0.8f, 0.85f, 0.95f, tabAlpha));
			py += 42;
		}

		for (size_t line = 1; line < tab.mMenuEntries.size(); ++line)
		{
			const auto& entry = tab.mMenuEntries[line];
			const bool isBack = (entry.mData == BACK);

			const bool isSelected = (mActiveMenu == &tab.mMenuEntries && (int)line == tab.mMenuEntries.mSelectedEntryIndex);
			const Color color = isSelected ? Color(1.0f, 1.0f, 0.0f, tabAlpha) : Color(1.0f, 1.0f, 1.0f, tabAlpha);

			int currentAbsoluteY1 = py - startY;

			if (isBack)
			{
				py += (tabIndex < 2) ? 22 : 16;
				drawer.printText(global::mOxyfontRegular, Recti(baseX, py, 0, 10), entry.mText, 5, color);
				py += 16;
			}
			else if (tabIndex == Tab::Id::MULTIPLAYER)
			{
				const bool isEditable = (entry.mData == MP_EDIT_NICK || entry.mData == MP_EDIT_ROOM || entry.mData == MP_EDIT_IP);
				const std::string label = isEditable ? (entry.mText + "  [EDITAR]") : entry.mText;
				drawer.printText(global::mOxyfontRegular, Recti(baseX, py, 0, 10), label, 5, color);
				py += 16;
			}
			else if (tabIndex == Tab::Id::EXTRAS)
			{
				const SharedDatabase::Secret* secret = SharedDatabase::getSecret(entry.mData);
				RMX_ASSERT(nullptr != secret, "Invalid secret ID");

				py += 8;
				const int localStartY = py;
				const int px = baseX + roundToInt(interpolate(12.0f, 0.0f, entry.mAnimation.mHighlight));

				DrawerTexture& frameTexture = global::mAchievementsFrame;
				DrawerTexture& secretImage = global::mSecretImage[secret->mType];
				drawer.drawRect(Recti(px - 185, py, frameTexture.getWidth(), frameTexture.getHeight()), frameTexture, Color(1.0f, 1.0f, 1.0f, tabAlpha * 0.5f));
				drawer.drawRect(Recti(px - 185, py, secretImage.getWidth() + 4, secretImage.getHeight() + 4), secretImage, Color(0.12f, 0.12f, 0.12f, tabAlpha));
				drawer.drawRect(Recti(px - 183, py + 2, secretImage.getWidth(), secretImage.getHeight()), secretImage, Color(1.0f, 1.0f, 1.0f, tabAlpha));
				py += 7;

				String name(secret->mName);
				name.upperCase();
				drawer.printText(global::mSonicFontC, Recti(px - 103, py + 12, 0, 10), name, 1, color);

				py = localStartY + 56;
				if (isSelected)
				{
					const Color color3(1.0f, 1.0f - std::fabs(std::fmod(FTX::getTime(), 1.0f) - 0.5f) * 2.0f, 0.0f, entry.mAnimation.mHighlight);
					drawer.printText(global::mOxyfontSmall, Recti(px + roundToInt(interpolate(50.0f, 0.0f, entry.mAnimation.mHighlight)), py - 11, 0, 10), "Press Enter to start", 2, color3);
				}
				py -= 8;
			}
			else if (tabIndex == Tab::Id::SECRETS)
			{
				if (line == 1)
				{
					py += 15;
					drawer.printText(global::mSonicFontB, Recti(baseX, py, 0, 10), String(0, "%d of %d achievements completed", mAchievementsCompleted, (int)SharedDatabase::getAchievements().size()), 5, Color(0.6f, 0.8f, 1.0f, alpha));
					py += 16;
				}

				const SharedDatabase::Secret* secret = SharedDatabase::getSecret(entry.mData);
				RMX_ASSERT(nullptr != secret, "Invalid secret ID");
				const bool isUnlocked = PlayerProgress::instance().mUnlocks.isSecretUnlocked(entry.mData);

				py += 8;
				const int localStartY = py;
				const int px = baseX + roundToInt(interpolate(12.0f, 0.0f, entry.mAnimation.mHighlight));

				DrawerTexture& frameTexture = global::mAchievementsFrame;
				DrawerTexture& secretImage = isUnlocked ? global::mSecretImage[secret->mType] : global::mSecretImage[secret->mType | 0x80000000];
				drawer.drawRect(Recti(px - 185, py, frameTexture.getWidth(), frameTexture.getHeight()), frameTexture, Color(1.0f, 1.0f, 1.0f, tabAlpha));
				drawer.drawRect(Recti(px - 183, py + 2, secretImage.getWidth(), secretImage.getHeight()), secretImage, Color(1.0f, 1.0f, 1.0f, tabAlpha));
				py += 7;

				String name(isUnlocked ? secret->mName : "???");
				name.upperCase();
				drawer.printText(global::mOxyfontRegular, Recti(px - 110, py, 0, 10), name, 1, color);

				const Color color2 = isSelected ? Color(1.0f, 1.0f, 0.6f, tabAlpha) : Color(0.9f, 0.9f, 0.9f, tabAlpha);
				if (isUnlocked)
				{
					std::vector<std::string_view>* textLines = nullptr;
					{
						const auto it = mDescriptionLinesCache.find(0x1000 + entry.mData);
						if (it == mDescriptionLinesCache.end())
						{
							textLines = &mDescriptionLinesCache[0x1000 + entry.mData];
							utils::splitTextIntoLines(*textLines, secret->mDescription, global::mOxyfontTiny, 260);
						}
						else
						{
							textLines = &it->second;
						}
					}

					py += (textLines->size() == 1) ? 9 : 5;

					for (const std::string_view& textLine : *textLines)
					{
						py += 10;
						drawer.printText(global::mOxyfontTiny, Recti(px - 105, py, 0, 10), textLine, 1, color2);
					}

					py = localStartY + 56;
				}
				else
				{
					String text(0, "Complete %d achievements to unlock", secret->mRequiredAchievements);
					py += 19;
					drawer.printText(global::mOxyfontTiny, Recti(px - 105, py, 0, 10), text, 1, color2);

					py = localStartY + 56;
				}
			}
			else if (tabIndex == Tab::Id::ACHIEVEMENTS)
			{
				const SharedDatabase::Achievement* achievement = SharedDatabase::getAchievement(entry.mData);
				RMX_ASSERT(nullptr != achievement, "Invalid achievement ID");
				const bool isComplete = (PlayerProgress::instance().mAchievements.getAchievementState(entry.mData) != 0);

				const int newSection = isComplete ? 2 : 1;
				if (section != newSection)
				{
					py += (line == 1) ? 15 : 30;
					drawer.printText(global::mSonicFontB, Recti(baseX, py, 0, 10), isComplete ? "* Completed achievements *" : "* Open achievements *", 5, Color(0.6f, 0.8f, 1.0f, tabAlpha));
					py += 16;
					section = newSection;

					if (line > 1)
					{
						currentAbsoluteY1 = py - startY;
					}
				}

				py += 8;
				const int localStartY = py;
				const int px = baseX + roundToInt(interpolate(12.0f, 0.0f, entry.mAnimation.mHighlight));

				DrawerTexture& frameTexture = global::mAchievementsFrame;
				DrawerTexture& achievementImage = global::mAchievementImage[achievement->mType | ((isSelected || isComplete) ? 0 : 0x80000000)];
				drawer.drawRect(Recti(px - 185, py, frameTexture.getWidth(), frameTexture.getHeight()), frameTexture, Color(1.0f, 1.0f, 1.0f, tabAlpha));
				drawer.drawRect(Recti(px - 183, py + 2, achievementImage.getWidth(), achievementImage.getHeight()), achievementImage, Color(1.0f, 1.0f, 1.0f, tabAlpha));
				py += 7;

				String name(achievement->mName);
				name.upperCase();
				drawer.printText(global::mOxyfontRegular, Recti(px - 110, py, 0, 10), name, 1, color);

				{
					std::vector<std::string_view>* textLines = nullptr;
					{
						const auto it = mDescriptionLinesCache.find(entry.mData);
						if (it == mDescriptionLinesCache.end())
						{
							textLines = &mDescriptionLinesCache[entry.mData];
							utils::splitTextIntoLines(*textLines, achievement->mDescription, global::mOxyfontTiny, 260);
							if (!achievement->mHint.empty())
								textLines->emplace_back("Hint: " + achievement->mHint);
						}
						else
						{
							textLines = &it->second;
						}
					}

					py += (textLines->size() == 1) ? 9 : 5;
					const Color color2 = isSelected ? Color(1.0f, 1.0f, 0.6f, tabAlpha) : Color(0.9f, 0.9f, 0.9f, tabAlpha);

					for (const std::string_view& textLine : *textLines)
					{
						py += 10;
						drawer.printText(global::mOxyfontTiny, Recti(px - 105, py, 0, 10), textLine, 1, color2);
					}
				}

				py = localStartY + 49;
			}
			else
			{
				drawer.printText(global::mOxyfontRegular, Recti(baseX, py, 0, 10), entry.mText, 5, color);
				py += 16;
			}

			if (isSelected)
			{
				const int currentAbsoluteY2 = py - startY;
				mScrolling.setCurrentSelection(currentAbsoluteY1 - 28, currentAbsoluteY2 + 34);
			}
		}
	}

	drawer.popScissor();

	// Tab titles
	{
		drawer.drawRect(Recti(anchorX - 200, -6, 400, 48), global::mOptionsTopBar, Color(1.0f, 1.0f, 1.0f, alpha));

		int py = 4;
		const auto& entry = mTabMenuEntries[0];
		const bool isSelected = (mActiveMenu == &mTabMenuEntries);
		const Color color = isSelected ? Color(1.0f, 1.0f, 0.0f, alpha) : Color(1.0f, 1.0f, 1.0f, alpha);

		const bool canGoLeft  = (entry.mSelectedIndex > 0);
		const bool canGoRight = (entry.mSelectedIndex < entry.mOptions.size() - 1);

		const int center = anchorX;
		int arrowDistance = 100;
		if (isSelected)
		{
			const int offset = (int)std::fmod(FTX::getTime() * 6.0f, 6.0f);
			arrowDistance += ((offset > 3) ? (6 - offset) : offset);
		}

		for (size_t k = 0; k < entry.mOptions.size(); ++k)
		{
			const Color color2 = (k == entry.mSelectedIndex) ? color : Color(0.9f, 0.9f, 0.9f, alpha * 0.8f);
			const std::string& text = entry.mOptions[k].mText;
			const int px = roundToInt(((float)k - mActiveTabAnimated) * 220.0f) + center - 80;
			drawer.printText(global::mSonicFontC, Recti(px, py, 160, 20), text, 5, color2);
		}

		if (canGoLeft)
			drawer.printText(global::mOxyfontRegular, Recti(center - arrowDistance, py + 6, 0, 10), "<", 5, color);
		if (canGoRight)
			drawer.printText(global::mOxyfontRegular, Recti(center + arrowDistance, py + 6, 0, 10), ">", 5, color);

		py += 36;

		if (isSelected)
		{
			mScrolling.setCurrentSelection(0, py);
		}
	}

	if (mTextEditTarget != TextEditTarget::NONE)
	{
		renderTextEditor(anchorX, alpha);
	}

	drawer.performRendering();
}

void ExtrasMenu::startCompetitionMode()
{
	Game::instance().startIntoCompetitionMode();
	GameApp::instance().onStartGame();
	mMenuBackground->setGameStartedMenu();
}

void ExtrasMenu::startBlueSphere()
{
	Game::instance().startIntoBlueSphere();
	GameApp::instance().onStartGame();
	mMenuBackground->setGameStartedMenu();
}

void ExtrasMenu::startLevelSelect()
{
	Game::instance().startIntoLevelSelect();
	GameApp::instance().onStartGame();
	mMenuBackground->setGameStartedMenu();
}

void ExtrasMenu::goBack()
{
	playMenuSound(0xad);
	mMenuBackground->openMainMenu();
	mState = State::FADE_TO_MENU;
}
