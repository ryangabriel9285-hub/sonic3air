/*
*	Part of the Oxygen Engine / Sonic 3 A.I.R. software distribution.
*	Copyright (C) 2017-2026 by Eukaryot
*
*	Published under the GNU GPLv3 open source software license, see license.txt
*	or https://www.gnu.org/licenses/gpl-3.0.en.html
*/

#include "sonic3air/pch.h"
#include "sonic3air/menu/GameApp.h"
#include "sonic3air/menu/GameMenuManager.h"
#include "sonic3air/menu/MenuBackground.h"
#include "sonic3air/menu/PauseMenu.h"
#include "sonic3air/menu/SharedResources.h"
#include "sonic3air/menu/TimeAttackResultsMenu.h"
#include "sonic3air/menu/context/ApplicationContextMenu.h"
#include "sonic3air/menu/overlays/SecretUnlockedWindow.h"
#include "sonic3air/menu/overlays/SkippableCutsceneWindow.h"
#include "sonic3air/audio/AudioOut.h"
#include "sonic3air/data/SharedDatabase.h"
#include "sonic3air/helper/GameUtils.h"
#include "sonic3air/Game.h"

#include "oxygen/application/Application.h"
#include "oxygen/application/Configuration.h"
#include "oxygen/application/gameview/GameView.h"
#include "oxygen/application/input/ControlsIn.h"
#include "oxygen/application/input/InputManager.h"
#include "oxygen/application/video/VideoOut.h"
#include "oxygen/engine/EngineMain.h"
#include "oxygen/helper/FileHelper.h"
#include "oxygen/menu/imgui/ImGuiManager.h"
#include "oxygen/menu/imgui/implementations/ImGuiFileBrowser.h"
#include "oxygen/network/netplay/NetplayManager.h"
#include "oxygen/network/netplay/NetplayHost.h"
#include "oxygen/network/netplay/NetplayClient.h"
#include "oxygen/platform/PlatformFunctions.h"
#include "oxygen/rendering/utils/RenderUtils.h"
#include "oxygen/simulation/EmulatorInterface.h"
#include "oxygen/simulation/Simulation.h"


namespace
{
	static const constexpr float DISCLAIMER_FADE_IN_TIME  = 0.8f;
	static const constexpr float DISCLAIMER_FADE_OUT_TIME = 0.2f;
	static const constexpr float AVATAR_SEND_INTERVAL     = 0.033f;

	static float sAvatarSendTimer = 0.0f;
	static uint32 sAvatarSendCounter = 0;
	static bool sWasInFreeRoamLevel = false;
	static netplay_mp::AvatarState sLastLocalState;
	static bool sLocalLevelActive = false;

	std::string toHex4(uint16 value)
	{
		static const char HEX[] = "0123456789ABCDEF";
		std::string out(4, '0');
		out[0] = HEX[(value >> 12) & 0xf];
		out[1] = HEX[(value >> 8) & 0xf];
		out[2] = HEX[(value >> 4) & 0xf];
		out[3] = HEX[value & 0xf];
		return out;
	}

	void sendHiddenAvatarIfNeeded(NetplayHost* host, NetplayClient* client)
	{
		if (!sWasInFreeRoamLevel)
			return;
		sWasInFreeRoamLevel = false;

		netplay_mp::AvatarState hidden;
		hidden.mZoneAndAct = 0xffff;
		if (host != nullptr)
			host->sendLocalAvatarState(hidden, true);
		if (client != nullptr)
			client->sendLocalAvatarState(hidden, true);
	}

	void updateNetplayCoopAvatars(float timeElapsed, bool isInGame)
	{
		sLocalLevelActive = false;
		NetplayManager& netplay = NetplayManager::instance();
		NetplayHost* host = netplay.getNetplayHost();
		NetplayClient* client = netplay.getNetplayClient();

		const bool freeRoamHost = (host != nullptr && host->isFreeRoamMode());
		const bool freeRoamClient = (client != nullptr && client->isFreeRoamMode());
		if (!freeRoamHost && !freeRoamClient)
		{
			sWasInFreeRoamLevel = false;
			sAvatarSendTimer = 0.0f;
			sAvatarSendCounter = 0;
			return;
		}

		// Keep UDP sockets alive across menus, character select, Competition Mode, and gameplay
		netplay.updateConnections(timeElapsed);

		if (freeRoamHost)
			host->tickRemoteAvatars();
		if (freeRoamClient)
			client->tickRemoteAvatars();

		EmulatorInterface& emulatorInterface = EmulatorInterface::instance();
		const uint8 gameMode = emulatorInterface.readMemory8(0xfffff600);
		const bool isMainGame = (gameMode == 0x0c);
		if (!isInGame && !isMainGame)
		{
			sendHiddenAvatarIfNeeded(freeRoamHost ? host : nullptr, freeRoamClient ? client : nullptr);
			return;
		}

		if (!isMainGame)
		{
			sendHiddenAvatarIfNeeded(freeRoamHost ? host : nullptr, freeRoamClient ? client : nullptr);
			return;
		}

		// Read local player state using verified Sonic 3 A.I.R. 68k RAM addresses (works in Normal & Competition Mode)
		netplay_mp::AvatarState localState;
		localState.mValid = true;
		localState.mCharacter = emulatorInterface.readMemory8(0xffffb038);
		localState.mZoneAndAct = emulatorInterface.readMemory16(0xffffee4e);
		localState.mFrameCounter = emulatorInterface.readMemory16(0xfffffe04);
		localState.mPosX = static_cast<int16>(emulatorInterface.readMemory16(0xffffb010));
		localState.mPosY = static_cast<int16>(emulatorInterface.readMemory16(0xffffb014));
		localState.mSprite = emulatorInterface.readMemory16(0x801002);
		localState.mRotation = emulatorInterface.readMemory8(0xffffb026);

		const float vx = static_cast<float>(static_cast<int16>(emulatorInterface.readMemory16(0xffffb018)));
		const float vy = static_cast<float>(static_cast<int16>(emulatorInterface.readMemory16(0xffffb01a)));
		localState.mMoveDirection = static_cast<uint8>(roundToInt(std::atan2(vy, vx) * 128.0f / PI_FLOAT));

		localState.mFlags = (emulatorInterface.readMemory8(0xffffb004) & 0x03);
		if (emulatorInterface.readMemory16(0xffffb00a) & 0x8000)                     { localState.mFlags |= netplay_mp::AVATAR_FLAG_PRIORITY; }
		if (emulatorInterface.readMemory8(0xffffb046) == 0x0e)                         { localState.mFlags |= netplay_mp::AVATAR_FLAG_LAYER; }
		if (emulatorInterface.readMemory16(0xfffffe10) != localState.mZoneAndAct)      { localState.mFlags |= netplay_mp::AVATAR_FLAG_ACT_TRANSITION; }

		sLastLocalState = localState;
		sLocalLevelActive = true;
		sWasInFreeRoamLevel = true;

		sAvatarSendTimer += timeElapsed;
		if (sAvatarSendTimer >= AVATAR_SEND_INTERVAL)
		{
			sAvatarSendTimer = 0.0f;
			// Send first 3 packets and every 15th packet reliably so state never gets stuck if UDP drops a frame
			const bool reliable = (sAvatarSendCounter < 3) || ((sAvatarSendCounter % 15) == 0);
			++sAvatarSendCounter;
			if (freeRoamHost)
				host->sendLocalAvatarState(localState, reliable);
			if (freeRoamClient)
				client->sendLocalAvatarState(localState, reliable);
		}
	}

	void computeAvatarScreenPos(EmulatorInterface& emulatorInterface, const netplay_mp::AvatarState& avatar, int& outPx, int& outPy)
	{
		const uint16 cameraX = emulatorInterface.readMemory16(0xffffee80);
		const uint16 cameraY = emulatorInterface.readMemory16(0xffffee84);
		int px = static_cast<int>(static_cast<uint16>(avatar.mPosX)) - static_cast<int>(cameraX);
		int py = static_cast<int>(static_cast<uint16>(avatar.mPosY)) - static_cast<int>(cameraY);

		// Level section fixes for AIZ 1 and ICZ 1 (same as GhostSync)
		if ((avatar.mZoneAndAct & 0xff00) == 0x0000)
		{
			if (avatar.mFlags & netplay_mp::AVATAR_FLAG_ACT_TRANSITION) { px += 0x2f00; py += 0x80; }
			if (sLastLocalState.mFlags & netplay_mp::AVATAR_FLAG_ACT_TRANSITION) { px -= 0x2f00; py -= 0x80; }
		}
		else if ((avatar.mZoneAndAct & 0xff00) == 0x0500)
		{
			if (avatar.mFlags & netplay_mp::AVATAR_FLAG_ACT_TRANSITION) { px += 0x6880; py -= 0x100; }
			if (sLastLocalState.mFlags & netplay_mp::AVATAR_FLAG_ACT_TRANSITION) { px -= 0x6880; py += 0x100; }
		}

		// Consider vertical level wrap
		if (emulatorInterface.readMemory16(0xffffee18) != 0)
		{
			const int levelHeightBitmask = static_cast<int>(emulatorInterface.readMemory16(0xffffeeaa));
			if (levelHeightBitmask > 0)
			{
				py &= levelHeightBitmask;
				if (py >= levelHeightBitmask / 2)
					py -= (levelHeightBitmask + 1);
			}
		}

		outPx = px;
		outPy = py;
	}

	void drawNetplayRemoteSprites()
	{
		if (!sLocalLevelActive)
			return;

		NetplayManager& netplay = NetplayManager::instance();
		NetplayHost* host = netplay.getNetplayHost();
		NetplayClient* client = netplay.getNetplayClient();
		const bool freeRoamHost = (host != nullptr && host->isFreeRoamMode());
		const bool freeRoamClient = (client != nullptr && client->isFreeRoamMode());
		if (!freeRoamHost && !freeRoamClient)
			return;

		EmulatorInterface& emulatorInterface = EmulatorInterface::instance();
		for (int i = 0; i < 4; ++i)
		{
			const netplay_mp::AvatarState& avatar = freeRoamHost ? host->getRemoteAvatar(i) : client->getRemoteAvatar(i);
			if (!avatar.mValid || avatar.mZoneAndAct != sLastLocalState.mZoneAndAct)
				continue;

			int px = 0;
			int py = 0;
			computeAvatarScreenPos(emulatorInterface, avatar, px, py);

			const float moveDirAngle = static_cast<float>(avatar.mMoveDirection) / 128.0f * PI_FLOAT;
			uint8 renderFlags = avatar.mFlags & 0x03;
			if (avatar.mFlags & netplay_mp::AVATAR_FLAG_PRIORITY)
				renderFlags |= 0x40;

			s3air::drawPlayerSprite(
				emulatorInterface,
				avatar.mCharacter,
				Vec2i(px, py),
				moveDirAngle,
				avatar.mSprite,
				renderFlags,
				avatar.mRotation,
				Color::WHITE,
				&avatar.mFrameCounter,
				Color(1.0f, 1.0f, 1.0f, 0.65f),
				static_cast<uint32>(avatar.mPlayerIndex + 1)
			);
		}
	}

	void renderNetplayOverlay(Drawer& drawer)
	{
		if (!sLocalLevelActive)
			return;

		NetplayManager& netplay = NetplayManager::instance();
		NetplayHost* host = netplay.getNetplayHost();
		NetplayClient* client = netplay.getNetplayClient();
		const bool freeRoamHost = (host != nullptr && host->isFreeRoamMode());
		const bool freeRoamClient = (client != nullptr && client->isFreeRoamMode());
		if (!freeRoamHost && !freeRoamClient)
			return;

		const int totalPlayers = freeRoamHost
			? (host->getConnectedClientCount() + 1)
			: ((client->getHostConnection().getState() == NetConnection::State::CONNECTED) ? 2 : 1);
		const uint32 rxCount = freeRoamHost ? host->getAvatarPacketsReceived() : client->getAvatarPacketsReceived();

		std::string remoteZoneText = "--";
		for (int i = 0; i < 4; ++i)
		{
			const netplay_mp::AvatarState& avatar = freeRoamHost ? host->getRemoteAvatar(i) : client->getRemoteAvatar(i);
			if (avatar.mValid && avatar.mZoneAndAct != 0xffff)
			{
				remoteZoneText = toHex4(avatar.mZoneAndAct);
				break;
			}
		}

		// Compact top-left live diagnostic badge so user can instantly verify connection, packets & stage match
		const std::string statusLine = "MP " + std::to_string(totalPlayers) + "/4 | RX:" + std::to_string(rxCount) + " | Z:" + toHex4(sLastLocalState.mZoneAndAct) + "/" + remoteZoneText;
		const Rectf screenRect = FTX::screenRect();
		const int badgeX = static_cast<int>(screenRect.x) + 8;
		const int badgeY = static_cast<int>(screenRect.y) + 8;
		drawer.drawRect(Recti(badgeX, badgeY, 224, 16), Color(0.02f, 0.06f, 0.14f, 0.78f));
		drawer.printText(global::mOxyfontTiny, Recti(badgeX + 4, badgeY + 4, 216, 10), statusLine, 5, (totalPlayers >= 2 && rxCount > 0) ? Color(0.45f, 1.0f, 0.55f, 1.0f) : Color(1.0f, 0.9f, 0.4f, 1.0f));

		// Guaranteed floating P1-P4 player tags projected onto game viewport
		const Vec2i gameSize = VideoOut::instance().getScreenRect().getSize();
		if (gameSize.x <= 0 || gameSize.y <= 0)
		{
			drawer.performRendering();
			return;
		}

		const Rectf viewRect = RenderUtils::getLetterBoxRect(screenRect, static_cast<float>(gameSize.x) / static_cast<float>(gameSize.y));
		const float scaleX = viewRect.width / static_cast<float>(gameSize.x);
		const float scaleY = viewRect.height / static_cast<float>(gameSize.y);
		EmulatorInterface& emulatorInterface = EmulatorInterface::instance();

		for (int i = 0; i < 4; ++i)
		{
			const netplay_mp::AvatarState& avatar = freeRoamHost ? host->getRemoteAvatar(i) : client->getRemoteAvatar(i);
			if (!avatar.mValid || avatar.mZoneAndAct != sLastLocalState.mZoneAndAct)
				continue;

			int px = 0;
			int py = 0;
			computeAvatarScreenPos(emulatorInterface, avatar, px, py);

			const bool offLeft   = (px < 8);
			const bool offRight  = (px > gameSize.x - 8);
			const bool offTop    = (py < 24);
			const bool offBottom = (py > gameSize.y - 8);

			const float clampedX = clamp(static_cast<float>(px), 16.0f, static_cast<float>(gameSize.x - 16));
			const float clampedY = clamp(static_cast<float>(py - 26), 14.0f, static_cast<float>(gameSize.y - 16));
			const int sx = static_cast<int>(viewRect.x + clampedX * scaleX);
			const int sy = static_cast<int>(viewRect.y + clampedY * scaleY);

			std::string tag = "P" + std::to_string(avatar.mPlayerIndex + 1);
			if (offLeft)        tag = "< " + tag;
			else if (offRight)  tag = tag + " >";
			else if (offTop)    tag = "^ " + tag;
			else if (offBottom) tag = tag + " v";

			float tagR = 0.25f;
			float tagG = 0.75f;
			float tagB = 1.0f;
			if (avatar.mCharacter == 1)      { tagR = 1.0f; tagG = 0.72f; tagB = 0.15f; }
			else if (avatar.mCharacter == 2) { tagR = 1.0f; tagG = 0.3f;  tagB = 0.3f; }
			const Color tagColor(tagR, tagG, tagB, 0.95f);

			drawer.drawRect(Recti(sx - 18, sy - 7, 36, 13), Color(0.0f, 0.0f, 0.0f, 0.72f));
			drawer.drawRect(Recti(sx - 18, sy + 5, 36, 2), tagColor);
			drawer.printText(global::mOxyfontTiny, Recti(sx - 18, sy - 5, 36, 10), tag, 5, tagColor);

			// Small center dot on exact remote player coordinates when visible on screen
			if (!offLeft && !offRight && !offTop && !offBottom)
			{
				const int bodyX = static_cast<int>(viewRect.x + static_cast<float>(px) * scaleX);
				const int bodyY = static_cast<int>(viewRect.y + static_cast<float>(py) * scaleY);
				drawer.drawRect(Recti(bodyX - 4, bodyY - 4, 8, 8), Color(tagR, tagG, tagB, 0.7f));
			}
		}

		drawer.performRendering();
	}
}


GameApp::GameApp() :
	mGameMenuManager(new GameMenuManager()),
	mMenuBackground(new MenuBackground()),
	mPauseMenu(new PauseMenu()),
	mTimeAttackResultsMenu(new TimeAttackResultsMenu())
{
	mGameMenuManager->initWithRoot(*mMenuBackground);
}

GameApp::~GameApp()
{
	delete mGameMenuManager;
	delete mMenuBackground;
	delete mPauseMenu;
	delete mTimeAttackResultsMenu;
	delete mSecretUnlockedWindow;
	delete mSkippableCutsceneWindow;
}

void GameApp::initialize()
{
	// Init shared resources
	global::loadSharedResources();

	mGameView = &Application::instance().getGameView();
	Simulation& simulation = Application::instance().getSimulation();
	simulation.setRunning(false);

	gotoPhase(Configuration::instance().mStartPhase);
	if (Configuration::instance().mLoadLevel >= 0 && Configuration::instance().mLoadLevel <= 0xffff)
	{
		Game::instance().startIntoLevel(Game::Mode::UNDEFINED, 0, Configuration::instance().mLoadLevel, Configuration::instance().mUseCharacters);
	}

	if (nullptr == mApplicationContextMenu)
	{
		mApplicationContextMenu = &createChild<ApplicationContextMenu>();
	}
}

void GameApp::deinitialize()
{
	// Remove children that get explicitly deleted
	if (nullptr != mMenuBackground)
		mGameView->removeChild(*mMenuBackground);
	if (nullptr != mPauseMenu)
		mGameView->removeChild(*mPauseMenu);
	if (nullptr != mTimeAttackResultsMenu)
		mGameView->removeChild(*mTimeAttackResultsMenu);
	if (nullptr != mSecretUnlockedWindow)
		mGameView->removeChild(*mSecretUnlockedWindow);
	if (nullptr != mSkippableCutsceneWindow)
		mGameView->removeChild(*mSkippableCutsceneWindow);
}

void GameApp::mouse(const rmx::MouseEvent& ev)
{
	GuiBase::mouse(ev);
}

void GameApp::keyboard(const rmx::KeyboardEvent& ev)
{
	GuiBase::keyboard(ev);
}

void GameApp::update(float timeElapsed)
{
	GuiBase::update(timeElapsed);

	// Update disclaimer fade-in / fade-out
	{
		const float dt = std::min(timeElapsed, 0.05f);
		if (mCurrentState == State::DISCLAIMER)
		{
			mDisclaimerVisibility = std::min(mDisclaimerVisibility + dt / DISCLAIMER_FADE_IN_TIME, 1.0f);

			mStateTimeout -= dt;
			if (mStateTimeout <= 0.0f || InputManager::instance().anythingPressed())
			{
				gotoPhase(1);
			}
		}
		else
		{
			if (mDisclaimerVisibility > 0.0f)
			{
				mDisclaimerVisibility -= dt / DISCLAIMER_FADE_OUT_TIME;
				if (mDisclaimerVisibility <= 0.0f)
				{
					mDisclaimerVisibility = 0.0f;
					mDisclaimerTexture.clearBitmap();	// Unload to save on RAM
				}
			}
		}
	}

	// Netplay CO-OP LIVRE: keep socket active everywhere & sync/render remote player sprites in-game
	updateNetplayCoopAvatars(timeElapsed, mCurrentState == State::INGAME);

	if (mCurrentState == State::INGAME)
	{
		// Input
		Game::instance().updateSpecialInput(timeElapsed);
	}

	// GUI
	mGameMenuManager->updateMenus();

	if (nullptr != mPauseMenu->getParent() && mPauseMenu->canBeRemoved())
	{
		mGameView->removeChild(*mPauseMenu);
	}

	if (nullptr != mRemoveChild && mRemoveChild->getParent() == mGameView)
	{
		mGameView->removeChild(*mRemoveChild);
		mRemoveChild = nullptr;
	}

	// Make sure the overlay windows are always on top
	if (nullptr != mSecretUnlockedWindow && nullptr != mSecretUnlockedWindow->getParent())
	{
		mSecretUnlockedWindow->getParent()->moveToFront(*mSecretUnlockedWindow);
	}
	if (nullptr != mSkippableCutsceneWindow && nullptr != mSkippableCutsceneWindow->getParent())
	{
		if (mSkippableCutsceneWindow->canBeRemoved())
		{
			mGameView->removeChild(*mSkippableCutsceneWindow);
		}
		else
		{
			mSkippableCutsceneWindow->getParent()->moveToFront(*mSkippableCutsceneWindow);
		}
	}
}

void GameApp::render()
{
	Drawer& drawer = EngineMain::instance().getDrawer();

	// Submit remote player sprites right before rendering so Simulation::updateFrame() never clears them
	drawNetplayRemoteSprites();

	if (mDisclaimerVisibility > 0.0f)
	{
		const Rectf rect = RenderUtils::getLetterBoxRect(FTX::screenRect(), (float)mDisclaimerTexture.getWidth() / (float)mDisclaimerTexture.getHeight());
		drawer.setBlendMode(BlendMode::OPAQUE);
		drawer.setSamplingMode(SamplingMode::BILINEAR);
		drawer.drawRect(rect, mDisclaimerTexture, Color(mDisclaimerVisibility, mDisclaimerVisibility, mDisclaimerVisibility));
		drawer.setSamplingMode(SamplingMode::POINT);
		drawer.performRendering();
	}

	GuiBase::render();

	// Render guaranteed floating P1-P4 markers & live MP diagnostic badge on top of game frame
	renderNetplayOverlay(drawer);
}

void GameApp::onStartGame()
{
	mCurrentState = State::INGAME;
	mRemoveChild = mMenuBackground;
	mGameView->setFadedIn();
}

void GameApp::openTitleScreen()
{
	mRemoveChild = mMenuBackground;
	mGameView->setFadedIn();
	gotoPhase(1);
}

void GameApp::openMainMenu()
{
	Application::instance().getSimulation().setRunning(false);
	AudioOut::instance().stopSoundContext(AudioOut::CONTEXT_INGAME + AudioOut::CONTEXT_MUSIC);
	AudioOut::instance().stopSoundContext(AudioOut::CONTEXT_INGAME + AudioOut::CONTEXT_SOUND);

	if (mPauseMenu->getParent() == mGameView)
		mGameView->removeChild(*mPauseMenu);
	if (mTimeAttackResultsMenu->getParent() == mGameView)
		mGameView->removeChild(*mTimeAttackResultsMenu);

	mCurrentState = State::MAIN_MENU;
	mGameView->addChild(*mMenuBackground);
	mGameView->startFadingIn();

	mGameMenuManager->forceRemoveAll();
	mMenuBackground->openGameStartedMenu();

	Game::instance().resetCurrentMode();
}

void GameApp::openOptionsMenuInGame()
{
	mRestoreGameResolution = VideoOut::instance().getScreenRect().getSize();
	Application::instance().getSimulation().setSpeed(0.0f);

	mCurrentState = State::INGAME_OPTIONS;

	mPauseMenu->setEnabled(false);
	mGameView->addChild(*mMenuBackground);
	mGameView->startFadingIn();
	mMenuBackground->openOptions(true);
}

void GameApp::onFadedOutOptions()
{
	if (mCurrentState == State::INGAME_OPTIONS)
	{
		// Coming from in-game options, then go back into the game
		if (mMenuBackground->getParent() == mGameView)
			mGameView->removeChild(*mMenuBackground);

		mPauseMenu->setEnabled(true);
		mPauseMenu->onReturnFromOptions();

		ControlsIn::instance().setAllIgnores();

		VideoOut::instance().setScreenSize(mRestoreGameResolution);

		GameApp::instance().getGameView().startFadingIn(0.1f);

		// TODO: Fade out the context instead
		AudioOut::instance().stopSoundContext(AudioOut::CONTEXT_MENU + AudioOut::CONTEXT_MUSIC);

		Application::instance().getSimulation().setSpeed(1.0f);

		mCurrentState = State::INGAME;
	}
}

void GameApp::onGamePaused(bool canRestart)
{
	showSkippableCutsceneWindow(false);

	Application::instance().getSimulation().setSpeed(0.0f);
	AudioOut::instance().pauseSoundContext(AudioOut::CONTEXT_INGAME + AudioOut::CONTEXT_MUSIC);
	AudioOut::instance().pauseSoundContext(AudioOut::CONTEXT_INGAME + AudioOut::CONTEXT_SOUND);

	mPauseMenu->enableRestart(canRestart);
	mPauseMenu->onFadeIn();
	if (nullptr == mPauseMenu->getParent())
	{
		mGameView->addChild(*mPauseMenu);
	}
}

void GameApp::restartTimeAttack()
{
	mCurrentState = State::INGAME;
	Game::instance().restartTimeAttack(true);
	mGameView->removeChild(*mTimeAttackResultsMenu);
}

void GameApp::returnToMenu()
{
	openMainMenu();
}

void GameApp::showTimeAttackResults(int hundreds, const std::vector<int>& otherTimes)
{
	mCurrentState = State::TIME_ATTACK_RESULTS;
	if (mTimeAttackResultsMenu->getParent() != mGameView)
	{
		mTimeAttackResultsMenu->setYourTime(hundreds);
		for (int time : otherTimes)
		{
			mTimeAttackResultsMenu->addOtherTime(time);
		}
		mTimeAttackResultsMenu->onFadeIn();

		mGameView->addChild(*mTimeAttackResultsMenu);
	}
}

void GameApp::enableStillImageBlur(bool enable, float timeout)
{
	mGameView->setStillImageMode(enable ? GameView::StillImageMode::BLURRING : GameView::StillImageMode::NONE, timeout);
}

void GameApp::showUnlockedWindow(SecretUnlockedWindow::EntryType entryType, const std::string& title, const std::string& content)
{
	if (nullptr == mSecretUnlockedWindow)
	{
		mSecretUnlockedWindow = new SecretUnlockedWindow();
	}
	mGameView->addChild(*mSecretUnlockedWindow);
	mSecretUnlockedWindow->show(entryType, title, content, (entryType == SecretUnlockedWindow::EntryType::SECRET) ? 0x68 : 0x63);
}

void GameApp::showSkippableCutsceneWindow(bool show)
{
	if (nullptr == mSkippableCutsceneWindow)
	{
		if (!show)
			return;
		mSkippableCutsceneWindow = &mGameView->createChild<SkippableCutsceneWindow>();
	}
	else
	{
		if (nullptr == mSkippableCutsceneWindow->getParent())
			mGameView->addChild(*mSkippableCutsceneWindow);
	}
	mSkippableCutsceneWindow->show(show);
}

bool GameApp::supportsFileBrowser()
{
#if defined(SUPPORT_IMGUI)
	return true;
#else
	return false;
#endif
}

bool GameApp::openFileBrowser()
{
#if defined(SUPPORT_IMGUI)
	ImGuiManager::instance().getOrAddImGuiContentProvider<ImGuiFileBrowser>(100);
	return true;
#else
	return false;
#endif
}

void GameApp::gotoPhase(int phaseNumber)
{
	switch (phaseNumber)
	{
		case 0:
		{
			// Start with the disclaimer
			mCurrentState = State::DISCLAIMER;
			mStateTimeout = 8.0f;
			InputManager::instance().setTouchInputMode(InputManager::TouchInputMode::FULLSCREEN_START);

			// Load disclaimer texture if not done already
			if (!mDisclaimerTexture.isValid())
			{
				FileHelper::loadTexture(mDisclaimerTexture, L"data/images/menu/disclaimer.png");
			}
			break;
		}

		case 1:
		{
			// Start with the intro & title screen
			mCurrentState = State::TITLE_SCREEN;
			Game::instance().startIntoTitleScreen();
			break;
		}

		case 2:
		{
			// Start with the main menu
			openMainMenu();
			break;
		}

		case 3:
		{
			// Start in-game
			mCurrentState = State::INGAME;
			Game::instance().resetCurrentMode();
			Simulation& simulation = Application::instance().getSimulation();
			simulation.setRunning(true);
			break;
		}
	}
}
