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

	static constexpr uint32 MP_OPT_NICK     = 0x2001;
	static constexpr uint32 MP_OPT_ROOM     = 0x2002;
	static constexpr uint32 MP_HOST_SERVER  = 0x2010;
	static constexpr uint32 MP_JOIN_SERVER  = 0x2011;
	static constexpr uint32 MP_HOST_DIRECT  = 0x2012;
	static constexpr uint32 MP_JOIN_DIRECT  = 0x2013;
	static constexpr uint32 MP_DISCONNECT   = 0x2014;

	static constexpr uint16 MP_DEFAULT_PORT = 28840;
	static const char* MP_DEFAULT_HOST_IP = "192.168.0.10";

	static const char* MP_ROOM_CODES[] = {
		"SALA-MP-01",
		"SALA-02",
		"SALA-03",
		"SALA-04",
		"SALA-05"
	};
	static constexpr int MP_ROOM_CODE_COUNT = 5;

	static const char* MP_NICK_PRESETS[] = {
		"Player",
		"Sonic",
		"Tails",
		"Knuckles",
		"Amy",
		"Shadow"
	};
	static constexpr int MP_NICK_PRESET_COUNT = 6;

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
	entries.resize(1);

	GameMenuEntry& nickEntry = entries.addEntry("NICKNAME:", MP_OPT_NICK);
	for (int i = 0; i < MP_NICK_PRESET_COUNT; ++i)
		nickEntry.addOption(MP_NICK_PRESETS[i], static_cast<uint32>(i));
	nickEntry.mSelectedIndex = mSelectedNickIndex;

	GameMenuEntry& roomEntry = entries.addEntry("SALA:", MP_OPT_ROOM);
	for (int i = 0; i < MP_ROOM_CODE_COUNT; ++i)
		roomEntry.addOption(MP_ROOM_CODES[i], static_cast<uint32>(i));
	roomEntry.mSelectedIndex = mSelectedRoomIndex;

	entries.addEntry("CRIAR SALA (SERVIDOR)", MP_HOST_SERVER);
	entries.addEntry("ENTRAR NA SALA (SERVIDOR)", MP_JOIN_SERVER);
	entries.addEntry("CRIAR SALA (WI-FI / LAN)", MP_HOST_DIRECT);
	entries.addEntry("ENTRAR (WI-FI / IP FIXO)", MP_JOIN_DIRECT);
	entries.addEntry("DESCONECTAR", MP_DISCONNECT);
	entries.addEntry("Back", BACK);
}

std::string ExtrasMenu::getSelectedRoomCode() const
{
	if (mSelectedRoomIndex >= 0 && mSelectedRoomIndex < MP_ROOM_CODE_COUNT)
		return MP_ROOM_CODES[mSelectedRoomIndex];
	return MP_ROOM_CODES[0];
}

std::string ExtrasMenu::getSelectedNickname() const
{
	if (mSelectedNickIndex >= 0 && mSelectedNickIndex < MP_NICK_PRESET_COUNT)
		return MP_NICK_PRESETS[mSelectedNickIndex];
	return MP_NICK_PRESETS[0];
}

void ExtrasMenu::handleMultiplayerAction(uint32 actionId)
{
	NetplayManager& netplay = NetplayManager::instance();
	const std::string roomCode = getSelectedRoomCode();
	const std::string nickname = getSelectedNickname();

	switch (actionId)
	{
		case MP_HOST_SERVER:
		{
			if (netplay.setupAsHost(false, MP_DEFAULT_PORT))
			{
				if (NetplayHost* host = netplay.getNetplayHost())
				{
					host->setRoomCode(roomCode);
					host->setLocalNickname(nickname);
					host->registerAtServer();
				}
				mMpStatusText = "Sala aberta: " + roomCode;
				playMenuSound(0x63);
			}
			else
			{
				mMpStatusText = "Erro ao abrir porta UDP";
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
				mMpStatusText = "Entrando na sala: " + roomCode;
				playMenuSound(0x63);
			}
			else
			{
				mMpStatusText = "Erro ao iniciar cliente";
				playMenuSound(0xb2);
			}
			break;
		}

		case MP_HOST_DIRECT:
		{
			if (netplay.setupAsHost(false, MP_DEFAULT_PORT))
			{
				if (NetplayHost* host = netplay.getNetplayHost())
				{
					host->setRoomCode(roomCode);
					host->setLocalNickname(nickname);
				}
				mMpStatusText = "LAN aberta na porta " + std::to_string(MP_DEFAULT_PORT);
				playMenuSound(0x63);
			}
			else
			{
				mMpStatusText = "Erro ao abrir LAN";
				playMenuSound(0xb2);
			}
			break;
		}

		case MP_JOIN_DIRECT:
		{
			netplay.startJoinDirect(MP_DEFAULT_HOST_IP, MP_DEFAULT_PORT);
			if (NetplayClient* client = netplay.getNetplayClient())
			{
				client->setRoomCode(roomCode);
				client->setLocalNickname(nickname);
				mMpStatusText = std::string("Conectando em ") + MP_DEFAULT_HOST_IP;
				playMenuSound(0x63);
			}
			else
			{
				mMpStatusText = "Erro ao conectar por IP";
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
}

void ExtrasMenu::update(float timeElapsed)
{
	GameMenuBase::update(timeElapsed);

	mActiveTabAnimated += clamp((float)mActiveTab - mActiveTabAnimated, -timeElapsed * 4.0f, timeElapsed * 4.0f);

	// Don't react to input during transitions
	if (mState == State::SHOW)
	{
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
			else if (result == GameMenuEntries::UpdateResult::OPTION_CHANGED && mActiveTab == Tab::Id::MULTIPLAYER)
			{
				const GameMenuEntry& changed = mTabs[Tab::Id::MULTIPLAYER].mMenuEntries.selected();
				if (changed.mData == MP_OPT_NICK)
					mSelectedNickIndex = static_cast<int>(changed.mSelectedIndex);
				else if (changed.mData == MP_OPT_ROOM)
					mSelectedRoomIndex = static_cast<int>(changed.mSelectedIndex);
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
							Game::instance().unlockSecret(selectedEntry.mData);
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
			std::string detailLine = std::string("IP LAN: ") + MP_DEFAULT_HOST_IP + ":" + std::to_string(MP_DEFAULT_PORT);

			if (host != nullptr)
			{
				switch (host->getHostState())
				{
					case NetplayHost::HostState::CONNECT_TO_SERVER: liveStatus = "Host: conectando ao servidor..."; break;
					case NetplayHost::HostState::REGISTERED:        liveStatus = "Host: aguardando jogadores"; break;
					case NetplayHost::HostState::GAME_RUNNING:      liveStatus = "Host: em partida"; break;
					case NetplayHost::HostState::FAILED:            liveStatus = "Host: falha na conexao"; break;
					default: break;
				}
				detailLine = "Jogadores: " + std::to_string(host->getPlayerConnections().size() + 1) + "/4  |  Sala: " + getSelectedRoomCode();
			}
			else if (client != nullptr)
			{
				switch (client->getState())
				{
					case NetplayClient::State::CONNECT_TO_SERVER: liveStatus = "Cliente: conectando ao servidor..."; break;
					case NetplayClient::State::REGISTERED:        liveStatus = "Cliente: procurando host..."; break;
					case NetplayClient::State::CONNECT_TO_HOST:   liveStatus = "Cliente: conectando ao host..."; break;
					case NetplayClient::State::CONNECTED:         liveStatus = "Cliente: conectado ao host!"; break;
					case NetplayClient::State::GAME_RUNNING:      liveStatus = "Cliente: em partida"; break;
					case NetplayClient::State::FAILED:            liveStatus = "Cliente: falha na conexao"; break;
					default: break;
				}
				detailLine = "Ping(f): " + std::to_string(client->getCurrentLatency()) + "  |  Sala: " + getSelectedRoomCode();
			}

			drawer.printText(global::mSonicFontB, Vec2i(baseX, py + 4), "NETPLAY 4 JOGADORES", 5, Color(0.55f, 0.8f, 1.0f, tabAlpha));
			drawer.printText(global::mOxyfontTiny, Vec2i(baseX, py + 17), liveStatus, 5, Color(0.95f, 0.95f, 0.7f, tabAlpha));
			drawer.printText(global::mOxyfontTiny, Vec2i(baseX, py + 28), detailLine, 5, Color(0.8f, 0.85f, 0.95f, tabAlpha));
			py += 44;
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
				if (!entry.mOptions.empty())
				{
					const size_t optIdx = (entry.mSelectedIndex < entry.mOptions.size()) ? entry.mSelectedIndex : 0;
					const std::string& optText = entry.mOptions[optIdx].mText;
					const std::string label = entry.mText + "  < " + optText + " >";
					drawer.printText(global::mOxyfontRegular, Recti(baseX, py, 0, 10), label, 5, color);
				}
				else
				{
					drawer.printText(global::mOxyfontRegular, Recti(baseX, py, 0, 10), entry.mText, 5, color);
				}
				py += 18;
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
