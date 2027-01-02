/*
*	Part of the Oxygen Engine / Sonic 3 A.I.R. software distribution.
*	Copyright (C) 2017-2026 by Eukaryot
*
*	Published under the GNU GPLv3 open source software license, see license.txt
*	or https://www.gnu.org/licenses/gpl-3.0.en.html
*/

#include "oxygen/pch.h"
#include "oxygen/network/netplay/NetplayHost.h"
#include "oxygen/network/netplay/NetplayManager.h"
#include "oxygen/application/Application.h"
#include "oxygen/application/input/ControlsIn.h"
#include "oxygen/engine/modding/ModManager.h"
#include "oxygen/simulation/Simulation.h"
#include "oxygen/simulation/SimulationState.h"


namespace
{
	void collectLocalActiveMods(std::vector<netplay_mp::ModEntry>& outMods)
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


NetplayHost::NetplayHost(ConnectionManager& connectionManager, NetplayManager& netplayManager) :
	mConnectionManager(connectionManager),
	mNetplayManager(netplayManager)
{
	mSessionID = computeSessionID();
}

NetplayHost::~NetplayHost()
{
	for (PlayerConnection* connection : mPlayerConnections)
	{
		if (connection != nullptr)
			connection->clear();
	}
	mPlayerConnections.clear();
}

void NetplayHost::setGameplayPaused(bool paused)
{
	mIsPaused = paused;
}

void NetplayHost::setSelectedGameMode(uint8 gameMode)
{
	mSelectedGameMode = (gameMode == netplay_mp::GAME_MODE_COMPETITION)
		? netplay_mp::GAME_MODE_COMPETITION
		: netplay_mp::GAME_MODE_NORMAL;
}

int NetplayHost::getConnectedClientCount() const
{
	int count = 0;
	for (const PlayerConnection* connection : mPlayerConnections)
	{
		if (connection != nullptr && connection->getState() == NetConnection::State::CONNECTED && connection->mModsVerified && !connection->mModCheckRejected)
			++count;
	}
	return count;
}

int NetplayHost::getPendingClientCount() const
{
	int count = 0;
	for (const PlayerConnection* connection : mPlayerConnections)
	{
		if (connection == nullptr || connection->mModCheckRejected)
			continue;
		const NetConnection::State state = connection->getState();
		if (state == NetConnection::State::DISCONNECTED || state == NetConnection::State::EMPTY)
			continue;
		if (state != NetConnection::State::CONNECTED || !connection->mModsVerified)
			++count;
	}
	return count;
}

uint8 NetplayHost::findFreePlayerIndex() const
{
	bool used[MAX_PLAYERS] = { false };
	used[0] = true;	// Host is always Player 1

	for (const PlayerConnection* connection : mPlayerConnections)
	{
		if (connection == nullptr || connection->mModCheckRejected)
			continue;
		const NetConnection::State state = connection->getState();
		if (state == NetConnection::State::DISCONNECTED || state == NetConnection::State::EMPTY)
			continue;
		if (connection->mPlayerIndex < MAX_PLAYERS)
			used[connection->mPlayerIndex] = true;
	}

	for (uint8 i = 1; i < MAX_PLAYERS; ++i)
	{
		if (!used[i])
			return i;
	}
	return 0xff;
}

uint64 NetplayHost::computeSessionID() const
{
	uint64 hash = rmx::startFNV1a_64();
	const uint64 nowMs = static_cast<uint64>(SDL_GetTicks64());
	hash = rmx::addToFNV1a_64(hash, reinterpret_cast<const uint8*>(&nowMs), sizeof(nowMs));
	return (hash == 0) ? 1 : hash;
}

void NetplayHost::registerAtServer()
{
	// Servers removed: Wi-Fi / LAN only mode
	mFailReason = "Apenas Wi-Fi / LAN ativado";
}

NetConnection* NetplayHost::createNetConnection(const SocketAddress& senderAddress)
{
	(void)senderAddress;

	const uint8 playerIndex = findFreePlayerIndex();
	if (playerIndex == 0xff)
		return nullptr;	// Room full (max 3 players)

	PlayerConnection* connection = new PlayerConnection();
	connection->mPlayerIndex = playerIndex;
	mPlayerConnections.push_back(connection);

	// Do NOT auto-start here: wait for Host to press INICIAR PARTIDA in Multiplayer menu
	return connection;
}

void NetplayHost::destroyNetConnection(NetConnection& connection)
{
	PlayerConnection& playerConnection = static_cast<PlayerConnection&>(connection);
	for (size_t i = 0; i < mPlayerConnections.size(); ++i)
	{
		if (mPlayerConnections[i] == &playerConnection)
		{
			mPlayerConnections.erase(mPlayerConnections.begin() + i);
			break;
		}
	}
}

void NetplayHost::updateConnection(float deltaSeconds)
{
	if (mHostState == HostState::GAME_RUNNING)
		return;

	mLobbyBroadcastTimer += deltaSeconds;
	if (mLobbyBroadcastTimer >= 0.5f)
	{
		mLobbyBroadcastTimer = 0.0f;

		const int totalPlayers = std::min<int>(MAX_PLAYERS, 1 + getConnectedClientCount());
		LobbyStatusPacket statusPacket;
		statusPacket.mConnectedPlayers = static_cast<uint8>(totalPlayers);
		statusPacket.mGameMode = mSelectedGameMode;

		for (PlayerConnection* connection : mPlayerConnections)
		{
			if (connection != nullptr && connection->getState() == NetConnection::State::CONNECTED && connection->mModsVerified && !connection->mModCheckRejected)
			{
				connection->sendPacket(statusPacket, NetConnection::SendFlags::UNRELIABLE);
			}
		}
	}
}

bool NetplayHost::onReceivedGameServerPacket(ReceivedPacketEvaluation& evaluation)
{
	(void)evaluation;
	return false;
}

void NetplayHost::startGame(uint8 gameMode)
{
	mSelectedGameMode = (gameMode == netplay_mp::GAME_MODE_COMPETITION)
		? netplay_mp::GAME_MODE_COMPETITION
		: netplay_mp::GAME_MODE_NORMAL;

	std::vector<netplay_mp::ModEntry> hostMods;
	collectLocalActiveMods(hostMods);
	const uint64 hostModsHash = netplay_mp::computeModsHash(hostMods);

	StartGamePacket packet;
	{
		packet.mGameBuildVersion = EngineMain::getDelegate().getAppMetaData().mBuildVersionNumber;
		packet.mTransferMode = 0;
		packet.mGameMode = mSelectedGameMode;
		packet.mFirstFrameNumber = 0;
		packet.mSessionID = mSessionID;
		packet.mModsHash = hostModsHash;

		const uint64* rngState = Application::instance().getSimulation().getSimulationState().getRandomNumberGenerator().accessState();
		for (int k = 0; k < 4; ++k)
			packet.mRNGState[k] = rngState[k];

		VectorBinarySerializer serializer(false, packet.mSerializedGameSettings);
		EngineMain::getDelegate().serializeGameSettings(serializer);
	}

	for (PlayerConnection* connection : mPlayerConnections)
	{
		if (connection != nullptr && connection->getState() == NetConnection::State::CONNECTED && connection->mModsVerified && !connection->mModCheckRejected)
		{
			connection->mLastReceivedFrameNumber = 0;
			connection->mLastReceivedInput = 0;
			connection->sendPacket(packet, NetConnection::SendFlags::NONE, &connection->mStartGamePacketID);
		}
	}

	mInputHistory.clear();
	mInputChecksum = rmx::startFNV1a_32();
	mRegularInputChecksum = mInputChecksum;
	mRegularChecksumFrameNumber = 0;

	mHostState = HostState::GAME_RUNNING;

	EngineMain::getDelegate().onStartNetplayGame(true);
}

void NetplayHost::onFrameUpdate(ControlsIn& controlsIn, uint32 frameNumber)
{
	if (mHostState != HostState::GAME_RUNNING)
		return;

	std::vector<PlayerConnection*> activeConnections;
	for (PlayerConnection* playerConnection : mPlayerConnections)
	{
		if (playerConnection == nullptr)
			continue;

		if (playerConnection->getState() == NetConnection::State::CONNECTED && playerConnection->mModsVerified && !playerConnection->mModCheckRejected)
		{
			activeConnections.push_back(playerConnection);
		}
		else if (playerConnection->mPlayerIndex > 0 && playerConnection->mPlayerIndex < MAX_PLAYERS)
		{
			// Never call destroyNetConnection directly here: ConnectionManager owns its lifetime.
			// Zero stale inputs so disconnected slot stays safe until ConnectionManager cleans it up.
			playerConnection->mLastReceivedInput = 0;
		}
	}

	// Add new frame to the history (always 3 slots: P1 Host, P2 Client, P3 Client or 0 for Knuckles AI)
	{
		mInputHistory.emplace_back();
		InputFrame& newInputFrame = mInputHistory.back();

		// Host's local input (Player 1)
		newInputFrame.mInputsByPlayer[0] = controlsIn.getInputFromController(0);

		// Last received input from each active client (slots 1 and 2)
		for (PlayerConnection* playerConnection : activeConnections)
		{
			if (playerConnection->mPlayerIndex > 0 && playerConnection->mPlayerIndex < MAX_PLAYERS)
			{
				newInputFrame.mInputsByPlayer[playerConnection->mPlayerIndex] = playerConnection->mLastReceivedInput;
			}
		}

		mInputChecksum = rmx::addToFNV1a_32(mInputChecksum, reinterpret_cast<uint8*>(newInputFrame.mInputsByPlayer), sizeof(newInputFrame.mInputsByPlayer));
		if (frameNumber % 200 == 0)
		{
			mRegularInputChecksum = mInputChecksum;
			mRegularChecksumFrameNumber = frameNumber;
		}

		while (mInputHistory.size() > 30)
			mInputHistory.pop_front();
	}

	// Apply synchronized 3-player inputs locally (Controller 2 = 0 when only 2P connected -> Knuckles AI runs deterministically!)
	{
		const InputFrame& inputFrame = mInputHistory.back();
		controlsIn.injectInputs(inputFrame.mInputsByPlayer, MAX_PLAYERS);
	}

	if (activeConnections.empty())
		return;

	const size_t numPlayers = MAX_PLAYERS;
	const size_t numFrames = std::min<size_t>(mInputHistory.size(), 12);

	GameStateIncrementPacket packet;
	packet.mGameplayState = mIsPaused ? netplay_mp::GAMEPLAY_STATE_PAUSED : netplay_mp::GAMEPLAY_STATE_RUNNING;
	packet.mPacketFlags = 0;
	packet.mNumPlayers = static_cast<uint8>(numPlayers);
	packet.mNumFrames = static_cast<uint8>(numFrames);
	packet.mFrameNumber = frameNumber;
	packet.mInputs.resize(numPlayers * numFrames);

	{
		size_t reverseFrameCount = 1;
		for (auto it = mInputHistory.rbegin(); it != mInputHistory.rend() && reverseFrameCount <= numFrames; ++it)
		{
			uint16* input = &packet.mInputs[(numFrames - reverseFrameCount) * numPlayers];
			for (size_t playerIndex = 0; playerIndex < numPlayers; ++playerIndex)
			{
				*input = it->mInputsByPlayer[playerIndex];
				++input;
			}
			++reverseFrameCount;
		}
	}

	if (mRegularChecksumFrameNumber > 0 && (frameNumber % 120) == 0)
	{
		packet.mPacketFlags |= netplay_mp::FLAG_HAS_CHECKSUM;
		packet.mHostChecksum = mRegularInputChecksum;
		packet.mHostChecksumFrame = static_cast<uint32>(mRegularChecksumFrameNumber);
	}

	for (PlayerConnection* playerConnection : activeConnections)
	{
		packet.mLastClientReceivedFrame = playerConnection->mLastReceivedFrameNumber;
		playerConnection->mCurrentLatency = (frameNumber >= playerConnection->mLastReceivedFrameNumber)
			? static_cast<int>(frameNumber - playerConnection->mLastReceivedFrameNumber)
			: 0;

		if (frameNumber < 3)
			playerConnection->sendPacket(packet, NetConnection::SendFlags::NONE);
		else
			playerConnection->sendPacket(packet, NetConnection::SendFlags::UNRELIABLE);
	}
}

bool NetplayHost::onReceivedPacket(ReceivedPacketEvaluation& evaluation)
{
	switch (evaluation.mPacketType)
	{
		case PlayerInputIncrementPacket::PACKET_TYPE:
		{
			PlayerInputIncrementPacket packet;
			if (!evaluation.readPacket(packet))
				return false;

			PlayerConnection& connection = static_cast<PlayerConnection&>(evaluation.mConnection);

			if (!packet.mInputs.empty() && packet.mFrameNumber > connection.mLastReceivedFrameNumber)
			{
				// Backfill any missing frames into recent input history (helps with Wi-Fi packet loss)
				const uint32 packetCount = static_cast<uint32>(packet.mInputs.size());
				const uint32 packetStartFrame = (packet.mFrameNumber + 1 >= packetCount) ? (packet.mFrameNumber + 1 - packetCount) : 0;

				if (connection.mPlayerIndex > 0 && connection.mPlayerIndex < MAX_PLAYERS && !mInputHistory.empty())
				{
					const size_t historySize = mInputHistory.size();
					const uint32 newestFrame = connection.mLastReceivedFrameNumber + 1;
					for (uint32 i = 0; i < packetCount; ++i)
					{
						const uint32 f = packetStartFrame + i;
						if (f >= newestFrame && f <= packet.mFrameNumber)
						{
							const uint32 ageFromBack = packet.mFrameNumber - f;
							if (ageFromBack < historySize)
							{
								mInputHistory[historySize - 1 - ageFromBack].mInputsByPlayer[connection.mPlayerIndex] = packet.mInputs[i];
							}
						}
					}
				}

				connection.mLastReceivedFrameNumber = packet.mFrameNumber;
				connection.mLastReceivedInput = packet.mInputs.back();
			}

			return true;
		}

		case LobbyStatusPacket::PACKET_TYPE:
		{
			LobbyStatusPacket packet;
			if (!evaluation.readPacket(packet))
				return false;

			// Force an immediate broadcast back so client shows the latest room player count right away
			mLobbyBroadcastTimer = 0.5f;
			return true;
		}

		case ModCheckRequestPacket::PACKET_TYPE:
		{
			ModCheckRequestPacket packet;
			if (!evaluation.readPacket(packet))
				return false;

			PlayerConnection& connection = static_cast<PlayerConnection&>(evaluation.mConnection);

			std::vector<netplay_mp::ModEntry> hostMods;
			collectLocalActiveMods(hostMods);
			const uint64 hostModsHash = netplay_mp::computeModsHash(hostMods);

			std::vector<netplay_mp::ModEntry> clientMods;
			std::string reason;
			bool accepted = false;

			if (!netplay_mp::decodeModList(packet.mModListBytes, clientMods))
			{
				reason = "Lista de mods invalida";
			}
			else if (clientMods.size() != static_cast<size_t>(packet.mModCount))
			{
				reason = "Lista de mods incompleta";
			}
			else if (netplay_mp::compareModLists(hostMods, clientMods, reason))
			{
				accepted = (packet.mModsHash == hostModsHash);
				if (!accepted)
					reason = "Hash de mods diferente do Host";
			}

			connection.mModsVerified = accepted;
			connection.mModCheckRejected = !accepted;
			if (accepted)
			{
				mLastModMismatchText.clear();
				mLobbyBroadcastTimer = 0.5f;
			}
			else
			{
				mLastModMismatchText = reason;
			}

			ModCheckResultPacket result;
			result.mAccepted = accepted ? 1 : 0;
			result.mHostModsHash = hostModsHash;
			if (!reason.empty())
				result.mReasonBytes.assign(reason.begin(), reason.end());
			connection.sendPacket(result, NetConnection::SendFlags::NONE);
			return true;
		}
	}

	return false;
}

uint32 NetplayHost::getRegularInputChecksum(int& outFrameNumber) const
{
	outFrameNumber = mRegularChecksumFrameNumber;
	return mRegularInputChecksum;
}
