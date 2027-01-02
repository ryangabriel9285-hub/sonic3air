/*
*	Part of the Oxygen Engine / Sonic 3 A.I.R. software distribution.
*	Copyright (C) 2017-2026 by Eukaryot
*
*	Published under the GNU GPLv3 open source software license, see license.txt
*	or https://www.gnu.org/licenses/gpl-3.0.en.html
*/

#include "oxygen/pch.h"
#include "oxygen/network/netplay/NetplayClient.h"
#include "oxygen/network/netplay/NetplayManager.h"
#include "oxygen/network/netplay/NetplayPackets.h"
#include "oxygen/application/Application.h"
#include "oxygen/application/input/ControlsIn.h"
#include "oxygen/engine/modding/ModManager.h"
#include "oxygen/simulation/Simulation.h"
#include "oxygen/simulation/SimulationState.h"


namespace
{
	void collectLocalActiveModsClient(std::vector<netplay_mp::ModEntry>& outMods)
	{
		outMods.clear();
		const std::vector<Mod*>& activeMods = ModManager::instance().getActiveMods();
		for (const Mod* mod : activeMods)
		{
			if (mod == nullptr)
				continue;
			netplay_mp::ModEntry entry;
			entry.mId = mod->mUniqueID.empty() ? mod->mDirectoryName : mod->mUniqueID;
			if (entry.mId.empty())
				continue;
			entry.mVersion = mod->mModVersion;
			entry.mDisplayName = mod->mDisplayName.empty() ? entry.mId : mod->mDisplayName;
			outMods.push_back(entry);
		}
		netplay_mp::sortAndNormalizeModList(outMods);
	}
}


NetplayClient::NetplayClient(ConnectionManager& connectionManager, NetplayManager& netplayManager) :
	mConnectionManager(connectionManager),
	mNetplayManager(netplayManager)
{
}

NetplayClient::~NetplayClient()
{
	mHostConnection.clear();
}

bool NetplayClient::consumePendingGameStart(uint8& outGameMode)
{
	if (!mPendingGameStart)
		return false;
	mPendingGameStart = false;
	outGameMode = mGameMode;
	return true;
}

void NetplayClient::joinViaServer()
{
	// Servers removed: Wi-Fi / LAN only mode
	mFailReason = "Apenas Wi-Fi / LAN ativado";
	mState = State::FAILED;
}

void NetplayClient::sendModCheckRequest()
{
	std::vector<netplay_mp::ModEntry> localMods;
	collectLocalActiveModsClient(localMods);
	mLocalModsHash = netplay_mp::computeModsHash(localMods);

	ModCheckRequestPacket req;
	req.mModsHash = mLocalModsHash;
	req.mModCount = static_cast<uint8>(std::min(localMods.size(), netplay_mp::MAX_MOD_LIST_COUNT));
	netplay_mp::encodeModList(localMods, req.mModListBytes);
	mHostConnection.sendPacket(req, NetConnection::SendFlags::NONE);
}

void NetplayClient::connectDirectlyToHost(std::string_view ip, uint16 port)
{
	mHostConnection.clear();
	mFailReason.clear();
	mConnectTimer = 0.0f;
	mLobbyPingTimer = 0.0f;
	mModCheckTimer = 0.0f;
	mLocalModsHash = 0;
	mPendingDisconnect = false;
	mModCheckState = ModCheckState::NONE;
	mLobbyConnectedPlayers = 1;
	mLobbyGameMode = netplay_mp::GAME_MODE_NORMAL;
	mPendingGameStart = false;
	mGameMode = netplay_mp::GAME_MODE_NORMAL;
	mHostConnection.startConnectTo(mConnectionManager, SocketAddress(ip, port));
	mState = State::CONNECT_TO_HOST;
}

void NetplayClient::updateConnection(float deltaSeconds)
{
	if (mPendingDisconnect)
	{
		mPendingDisconnect = false;
		mHostConnection.clear();
		return;
	}

	switch (mState)
	{
		case State::CONNECT_TO_HOST:
		{
			mConnectTimer += deltaSeconds;
			const NetConnection::State connState = mHostConnection.getState();
			if (connState == NetConnection::State::CONNECTED)
			{
				mFailReason.clear();
				mState = State::CONNECTED;
				mModCheckState = ModCheckState::CHECKING;
				mModCheckTimer = 0.0f;
				mLobbyConnectedPlayers = 1;
				mLobbyPingTimer = 0.0f;
				sendModCheckRequest();
			}
			else if (connState == NetConnection::State::DISCONNECTED)
			{
				mFailReason = "Host recusou ou sala cheia (max 3)";
				mState = State::FAILED;
			}
			else if (mConnectTimer >= 12.0f)
			{
				mFailReason = "Tempo esgotado (verifique IP/porta)";
				mState = State::FAILED;
			}
			break;
		}

		case State::CONNECTED:
		{
			const NetConnection::State connState = mHostConnection.getState();
			if (connState == NetConnection::State::DISCONNECTED || connState == NetConnection::State::EMPTY)
			{
				mLobbyConnectedPlayers = 1;
				mModCheckState = ModCheckState::NONE;
				mFailReason = "Host desconectou";
				mState = State::FAILED;
				break;
			}

			if (mModCheckState == ModCheckState::CHECKING)
			{
				mModCheckTimer += deltaSeconds;
				if (mModCheckTimer >= 1.5f)
				{
					mModCheckTimer = 0.0f;
					sendModCheckRequest();
				}
				break;
			}

			if (mModCheckState != ModCheckState::OK)
				break;

			mLobbyPingTimer += deltaSeconds;
			if (mLobbyPingTimer >= 0.8f)
			{
				mLobbyPingTimer = 0.0f;
				LobbyStatusPacket hello;
				hello.mConnectedPlayers = static_cast<uint8>(std::max<int>(1, mLobbyConnectedPlayers));
				hello.mGameMode = mLobbyGameMode;
				mHostConnection.sendPacket(hello, NetConnection::SendFlags::UNRELIABLE);
			}
			break;
		}

		default:
			break;
	}
}

bool NetplayClient::onReceivedGameServerPacket(ReceivedPacketEvaluation& evaluation)
{
	(void)evaluation;
	return false;
}

bool NetplayClient::canBeginNextFrame(uint32 frameNumber)
{
	if (mHostPaused)
		return false;

	if (frameNumber >= mNextFrameNumber)
	{
		// Wait cleanly for real host packets so lockstep stays deterministic without desync.
		// Before the first packet arrives, allow frame 0 after ~0.5s so screen never stays black forever.
		// During gameplay, only break lockstep after ~2s of silence (e.g. Android paused host in split-screen).
		const int maxWaitChecks = (!mHasReceivedAnyGamePacket && frameNumber == 0) ? 30 : 120;
		++mStallFrameChecks;
		if (mStallFrameChecks >= maxWaitChecks)
		{
			mStallFrameChecks = 0;
			return true;
		}
		return false;
	}

	mStallFrameChecks = 0;
	return true;
}

void NetplayClient::onFrameUpdate(ControlsIn& controlsIn, uint32 frameNumber)
{
	if (mHostConnection.getState() != NetConnection::State::CONNECTED)
		return;

	// Save redundant history of local inputs so Wi-Fi packet loss does not drop button presses
	mLocalInputHistory.push_back(controlsIn.getInputFromController(0));
	while (mLocalInputHistory.size() > 6)
		mLocalInputHistory.pop_front();

	// Send recent inputs to host
	{
		PlayerInputIncrementPacket packet;
		packet.mFrameNumber = frameNumber;
		packet.mNumFrames = static_cast<uint8>(mLocalInputHistory.size());
		packet.mPacketFlags = 0;
		packet.mInputs.assign(mLocalInputHistory.begin(), mLocalInputHistory.end());
		mHostConnection.sendPacket(packet, NetConnection::SendFlags::UNRELIABLE);
	}

	// Inject synchronized 3-player inputs received from host
	if (!mReceivedFrames.empty() && mNextFrameNumber > frameNumber)
	{
		const int indexFromBack = static_cast<int>(mNextFrameNumber - frameNumber - 1);
		if (indexFromBack >= 0 && indexFromBack < static_cast<int>(mReceivedFrames.size()))
		{
			auto it = mReceivedFrames.rbegin();
			for (int k = 0; k < indexFromBack; ++k)
				++it;

			controlsIn.injectInputs(it->mInputsByPlayer, MAX_PLAYERS);
		}
	}
}

bool NetplayClient::onReceivedPacket(ReceivedPacketEvaluation& evaluation)
{
	switch (evaluation.mPacketType)
	{
		case StartGamePacket::PACKET_TYPE:
		{
			StartGamePacket packet;
			if (!evaluation.readPacket(packet))
				return false;

			startGame(packet);
			return true;
		}

		case GameStateIncrementPacket::PACKET_TYPE:
		{
			GameStateIncrementPacket packet;
			if (!evaluation.readPacket(packet))
				return false;

			mHostPaused = (packet.mGameplayState == netplay_mp::GAMEPLAY_STATE_PAUSED);

			if ((packet.mPacketFlags & netplay_mp::FLAG_HAS_CHECKSUM) != 0)
			{
				if (mRegularChecksumFrameNumber > 0 && static_cast<uint32>(mRegularChecksumFrameNumber) == packet.mHostChecksumFrame)
				{
					if (mRegularInputChecksum != packet.mHostChecksum)
					{
						// Never call RMX_ERROR on Android (blocks thread with AlertDialog)
						mDesyncDetected = true;
					}
				}
			}

			mHasReceivedAnyGamePacket = true;
			mStallFrameChecks = 0;

			// If host restarted a level/simulation with a much lower frame number, re-sync cleanly
			if (packet.mFrameNumber + 30 < mNextFrameNumber)
			{
				mReceivedFrames.clear();
				mNextFrameNumber = packet.mFrameNumber;
			}
			else if (packet.mFrameNumber < mNextFrameNumber)
			{
				return true;
			}

			if (packet.mNumPlayers == 0 || packet.mNumPlayers > MAX_PLAYERS)
				return true;

			const size_t expectedInputs = static_cast<size_t>(packet.mNumPlayers) * static_cast<size_t>(packet.mNumFrames);
			if (packet.mInputs.size() < expectedInputs || packet.mNumFrames == 0)
				return true;

			const size_t currentFramesGap = static_cast<size_t>(packet.mFrameNumber - mNextFrameNumber + 1);
			const size_t numFramesToCopy = std::min<size_t>(currentFramesGap, packet.mNumFrames);
			if (numFramesToCopy < currentFramesGap)
			{
				// Never call RMX_ERROR on Android (blocks thread with AlertDialog)
				mDesyncDetected = true;
				mReceivedFrames.clear();
			}

			for (size_t k = 0; k < numFramesToCopy; ++k)
			{
				mReceivedFrames.emplace_back();
				ReceivedFrame& newFrame = mReceivedFrames.back();
				const uint16* input = &packet.mInputs[static_cast<size_t>(packet.mNumPlayers) * (packet.mNumFrames - numFramesToCopy + k)];
				for (int playerIndex = 0; playerIndex < std::min<int>(packet.mNumPlayers, MAX_PLAYERS); ++playerIndex)
				{
					newFrame.mInputsByPlayer[playerIndex] = *input;
					++input;
				}

				mInputChecksum = rmx::addToFNV1a_32(mInputChecksum, reinterpret_cast<uint8*>(newFrame.mInputsByPlayer), sizeof(newFrame.mInputsByPlayer));
				const int frameNumber = static_cast<int>(packet.mFrameNumber - (numFramesToCopy - 1 - k));
				if (frameNumber % 200 == 0)
				{
					mRegularInputChecksum = mInputChecksum;
					mRegularChecksumFrameNumber = frameNumber;
				}
			}

			// Keep memory bounded on long sessions
			while (mReceivedFrames.size() > 120)
				mReceivedFrames.pop_front();

			mNextFrameNumber = packet.mFrameNumber + 1;

			mCurrentLatency = (packet.mFrameNumber >= packet.mLastClientReceivedFrame)
				? static_cast<int>(packet.mFrameNumber - packet.mLastClientReceivedFrame)
				: 0;

			return true;
		}

		case LobbyStatusPacket::PACKET_TYPE:
		{
			LobbyStatusPacket packet;
			if (!evaluation.readPacket(packet))
				return false;

			if (mModCheckState == ModCheckState::OK)
			{
				mLobbyConnectedPlayers = std::max<int>(1, std::min<int>(MAX_PLAYERS, packet.mConnectedPlayers));
				mLobbyGameMode = (packet.mGameMode == netplay_mp::GAME_MODE_COMPETITION)
					? netplay_mp::GAME_MODE_COMPETITION
					: netplay_mp::GAME_MODE_NORMAL;
			}
			return true;
		}

		case ModCheckResultPacket::PACKET_TYPE:
		{
			ModCheckResultPacket packet;
			if (!evaluation.readPacket(packet))
				return false;

			if (packet.mAccepted == 1)
			{
				mModCheckState = ModCheckState::OK;
				mLobbyConnectedPlayers = std::max<int>(2, mLobbyConnectedPlayers);
				mLobbyPingTimer = 1.0f;
			}
			else
			{
				std::string reason(packet.mReasonBytes.begin(), packet.mReasonBytes.end());
				reason = netplay_mp::sanitizeModField(reason, netplay_mp::MAX_MOD_REASON_BYTES, true);
				mFailReason = reason.empty() ? "Mods diferentes do Host" : reason;
				mModCheckState = ModCheckState::REJECTED;
				mLobbyConnectedPlayers = 1;
				mState = State::FAILED;
				mPendingDisconnect = true;
			}
			return true;
		}
	}

	return false;
}

bool NetplayClient::onReceivedConnectionlessPacket(ConnectionlessPacketEvaluation& evaluation)
{
	(void)evaluation;
	return false;
}

uint32 NetplayClient::getRegularInputChecksum(int& outFrameNumber) const
{
	outFrameNumber = mRegularChecksumFrameNumber;
	return mRegularInputChecksum;
}

void NetplayClient::startGame(const StartGamePacket& packet)
{
	// Final safety gate: verify active mods & exact versions still match Host
	std::vector<netplay_mp::ModEntry> localMods;
	collectLocalActiveModsClient(localMods);
	const uint64 currentHash = netplay_mp::computeModsHash(localMods);
	if (mModCheckState != ModCheckState::OK || currentHash != packet.mModsHash)
	{
		mFailReason = "Mods mudaram! Use os mesmos mods/versoes do Host";
		mModCheckState = ModCheckState::REJECTED;
		mState = State::FAILED;
		mPendingDisconnect = true;
		return;
	}

	uint64* rngState = Application::instance().getSimulation().getSimulationState().getRandomNumberGenerator().accessState();
	for (int k = 0; k < 4; ++k)
		rngState[k] = packet.mRNGState[k];

	if (!packet.mSerializedGameSettings.empty())
	{
		VectorBinarySerializer serializer(true, packet.mSerializedGameSettings);
		EngineMain::getDelegate().serializeGameSettings(serializer);
	}

	mInputChecksum = rmx::startFNV1a_32();
	mRegularInputChecksum = mInputChecksum;
	mRegularChecksumFrameNumber = 0;
	mHostPaused = false;
	mDesyncDetected = false;
	mHasReceivedAnyGamePacket = false;
	mStallFrameChecks = 0;
	mLocalInputHistory.clear();
	mReceivedFrames.clear();
	mNextFrameNumber = packet.mFirstFrameNumber;

	mGameMode = (packet.mGameMode == netplay_mp::GAME_MODE_COMPETITION)
		? netplay_mp::GAME_MODE_COMPETITION
		: netplay_mp::GAME_MODE_NORMAL;
	mPendingGameStart = true;

	mState = State::GAME_RUNNING;

	EngineMain::getDelegate().onStartNetplayGame(false);
}
