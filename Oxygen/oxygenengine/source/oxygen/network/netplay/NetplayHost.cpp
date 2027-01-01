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
#include "oxygen/network/EngineServerClient.h"
#include "oxygen/application/Application.h"
#include "oxygen/application/input/ControlsIn.h"
#include "oxygen/simulation/Simulation.h"
#include "oxygen/simulation/SimulationState.h"


NetplayHost::NetplayHost(ConnectionManager& connectionManager, NetplayManager& netplayManager) :
	mConnectionManager(connectionManager),
	mNetplayManager(netplayManager)
{
	mRoomCode = "SALA-MP-01";
	mLocalNickname = "Player";
	mPlayerNicknames[0] = mLocalNickname;
	mSessionID = computeSessionID();
}

NetplayHost::~NetplayHost()
{
	if (mHostState == HostState::GAME_RUNNING)
	{
		EngineMain::getDelegate().onStopNetplayGame(false);
	}

	// Destroy all connections to clients
	for (size_t k = 0; k < mPlayerConnections.size(); ++k)
	{
		mPlayerConnections[k]->clear();
		delete mPlayerConnections[k];
	}
	mPlayerConnections.clear();
}

void NetplayHost::setRoomCode(std::string_view roomCode)
{
	mRoomCode = std::string(roomCode.substr(0, 32));
	mSessionID = computeSessionID();
}

void NetplayHost::setLocalNickname(std::string_view nickname)
{
	mLocalNickname = std::string(nickname.substr(0, netplay_mp::MAX_NICKNAME_LENGTH));
	if (mLocalNickname.empty())
		mLocalNickname = "Host";
	mPlayerNicknames[0] = mLocalNickname;
	mNicknamesDirty = true;
}

void NetplayHost::setGameplayPaused(bool paused)
{
	mIsPaused = paused;
}

void NetplayHost::setDirectLanMode(bool enabled)
{
	mDirectLanMode = enabled;
	mFailReason.clear();
	mServerConnectTimer = 0.0f;
}

void NetplayHost::setFreeRoamMode(bool enabled)
{
	mFreeRoamMode = enabled;
	if (enabled)
	{
		mAvatarPacketsReceived = 0;
		for (int i = 0; i < MAX_PLAYERS; ++i)
			mRemoteAvatars[i] = netplay_mp::AvatarState();
	}
}

int NetplayHost::getConnectedClientCount() const
{
	int count = 0;
	for (const PlayerConnection* connection : mPlayerConnections)
	{
		if (connection != nullptr && connection->getState() == NetConnection::State::CONNECTED)
		{
			++count;
		}
	}
	return count;
}

const std::string& NetplayHost::getPlayerNickname(int playerIndex) const
{
	static const std::string EMPTY_STRING;
	if (playerIndex < 0 || playerIndex >= MAX_PLAYERS)
		return EMPTY_STRING;
	return mPlayerNicknames[playerIndex];
}

const netplay_mp::AvatarState& NetplayHost::getRemoteAvatar(int playerIndex) const
{
	static const netplay_mp::AvatarState EMPTY_AVATAR;
	if (playerIndex < 0 || playerIndex >= MAX_PLAYERS)
		return EMPTY_AVATAR;
	return mRemoteAvatars[playerIndex];
}

void NetplayHost::sendLocalAvatarState(const netplay_mp::AvatarState& state, bool reliable)
{
	if (!mFreeRoamMode)
		return;

	PlayerAvatarStatePacket packet;
	packet.mPlayerIndex = 0;
	packet.mCharacter = state.mCharacter;
	packet.mZoneAndAct = state.mZoneAndAct;
	packet.mFrameCounter = state.mFrameCounter;
	packet.mPosX = state.mPosX;
	packet.mPosY = state.mPosY;
	packet.mSprite = state.mSprite;
	packet.mRotation = state.mRotation;
	packet.mMoveDirection = state.mMoveDirection;
	packet.mFlags = static_cast<uint8>(state.mFlags & ~netplay_mp::AVATAR_FLAG_HAS_NICKNAME);
	if (reliable && !mLocalNickname.empty())
	{
		packet.mFlags |= netplay_mp::AVATAR_FLAG_HAS_NICKNAME;
		packet.mNickname = mLocalNickname;
	}

	for (PlayerConnection* connection : mPlayerConnections)
	{
		if (connection != nullptr && connection->getState() == NetConnection::State::CONNECTED)
		{
			if (reliable)
				connection->sendPacket(packet, NetConnection::SendFlags::NONE);
			else
				connection->sendPacket(packet, NetConnection::SendFlags::UNRELIABLE);
		}
	}
}

void NetplayHost::tickRemoteAvatars()
{
	for (int i = 1; i < MAX_PLAYERS; ++i)
	{
		if (mRemoteAvatars[i].mValid)
		{
			++mRemoteAvatars[i].mAgeFrames;
			if (mRemoteAvatars[i].mAgeFrames > 1800)
			{
				mRemoteAvatars[i] = netplay_mp::AvatarState();
			}
		}
	}
}

void NetplayHost::registerAtServer()
{
	mDirectLanMode = false;
	mFailReason.clear();
	mServerConnectTimer = 0.0f;
	EngineServerClient::instance().connectToServer();
	mHostState = HostState::CONNECT_TO_SERVER;
}

uint8 NetplayHost::findFreePlayerIndex() const
{
	bool used[MAX_PLAYERS] = { true, false, false, false };	// Slot 0 belongs to the host
	for (const PlayerConnection* existing : mPlayerConnections)
	{
		if (existing != nullptr && existing->mPlayerIndex < MAX_PLAYERS)
			used[existing->mPlayerIndex] = true;
	}
	for (uint8 idx = 1; idx < MAX_PLAYERS; ++idx)
	{
		if (!used[idx])
			return idx;
	}
	return 0xff;
}

uint64 NetplayHost::computeSessionID() const
{
	std::string seed = "s3air-mp-room-" + mRoomCode;
	uint64 hash = rmx::getMurmur2_64(seed);
	if (hash == 0)
		hash = 0x12345;
	return hash;
}

void NetplayHost::rebuildNicknameList(std::vector<std::string>& outNicknames) const
{
	outNicknames.assign(MAX_PLAYERS, std::string());
	outNicknames[0] = mLocalNickname;
	for (const PlayerConnection* connection : mPlayerConnections)
	{
		if (connection != nullptr && connection->mPlayerIndex > 0 && connection->mPlayerIndex < MAX_PLAYERS)
		{
			outNicknames[connection->mPlayerIndex] = connection->mNickname.empty()
				? ("Player " + std::to_string(connection->mPlayerIndex + 1))
				: connection->mNickname;
		}
	}
}

NetConnection* NetplayHost::createNetConnection(const SocketAddress& senderAddress)
{
	// Remove from connecting players
	for (size_t k = 0; k < mConnectingPlayers.size(); ++k)
	{
		const ConnectingPlayer& player = mConnectingPlayers[k];
		if (player.mRemoteAddress == senderAddress)
		{
			mConnectingPlayers.erase(mConnectingPlayers.begin() + k);
			break;
		}
	}

	const uint8 freeSlot = findFreePlayerIndex();
	if (freeSlot >= MAX_PLAYERS)
	{
		// Lobby full
		return nullptr;
	}

	PlayerConnection* connection = new PlayerConnection();
	connection->mPlayerIndex = freeSlot;
	connection->mNickname = "Player " + std::to_string(freeSlot + 1);
	mPlayerNicknames[freeSlot] = connection->mNickname;
	mNicknamesDirty = true;

	mPlayerConnections.push_back(connection);
	return connection;
}

void NetplayHost::destroyNetConnection(NetConnection& connection)
{
	for (PlayerConnection* playerConnection : mPlayerConnections)
	{
		if (playerConnection == &connection)
		{
			if (playerConnection->mPlayerIndex > 0 && playerConnection->mPlayerIndex < MAX_PLAYERS)
			{
				mPlayerNicknames[playerConnection->mPlayerIndex].clear();
				mRemoteAvatars[playerConnection->mPlayerIndex] = netplay_mp::AvatarState();
				mNicknamesDirty = true;
			}
			break;
		}
	}
	vectorRemoveAll(mPlayerConnections, &connection);
}

void NetplayHost::updateConnection(float deltaSeconds)
{
	EngineServerClient& engineServerClient = EngineServerClient::instance();

	switch (mHostState)
	{
		case HostState::NONE:
		{
			// Direct Wi-Fi / LAN mode stays in HostState::NONE until a client completes the handshake
			if (!mFreeRoamMode && getConnectedClientCount() > 0)
			{
				startGame();
			}
			break;
		}

		case HostState::CONNECT_TO_SERVER:
		{
			mServerConnectTimer += deltaSeconds;
			engineServerClient.connectToServer();

			if (mServerConnectTimer >= 12.0f)
			{
				mFailReason = "Servidor indisponivel (use WI-FI/LAN)";
				mHostState = HostState::FAILED;
				break;
			}

			if (!engineServerClient.hasReceivedServerFeatures() || mNetplayManager.getExternalAddressQuery().mOwnExternalIP.empty())
				break;

			mRegistrationRequest = network::RegisterForNetplayRequest();
			mRegistrationRequest.mQuery.mIsHost = true;
			mRegistrationRequest.mQuery.mSessionID = mSessionID;
			mRegistrationRequest.mQuery.mGameSocketExternalIP = mNetplayManager.getExternalAddressQuery().mOwnExternalIP;
			mRegistrationRequest.mQuery.mGameSocketExternalPort = mNetplayManager.getExternalAddressQuery().mOwnExternalPort;
			engineServerClient.getServerConnection().sendRequest(mRegistrationRequest);

			mServerConnectTimer = 0.0f;
			mHostState = HostState::REGISTERED;
			break;
		}

		case HostState::REGISTERED:
		{
			if (mRegistrationRequest.hasResponse())
			{
				if (!mRegistrationRequest.mResponse.mSuccess)
				{
					mFailReason = "Servidor recusou a sala (use WI-FI/LAN)";
					mHostState = HostState::FAILED;
					break;
				}
			}

			if (!mFreeRoamMode && getConnectedClientCount() > 0)
			{
				startGame();
			}
			break;
		}

		default:
			break;
	}

	// Update connecting players
	for (size_t k = 0; k < mConnectingPlayers.size(); ++k)
	{
		ConnectingPlayer& player = mConnectingPlayers[k];
		player.mSendTimer += deltaSeconds;
		if (player.mSendTimer < 0.1f)
			continue;

		if (player.mSentPackets < 20)
		{
			sendPunchthroughPacket(player);
		}
		else
		{
			mConnectingPlayers.erase(mConnectingPlayers.begin() + k);
			--k;
		}
	}
}

bool NetplayHost::onReceivedGameServerPacket(ReceivedPacketEvaluation& evaluation)
{
	switch (evaluation.mPacketType)
	{
		case network::ConnectToNetplayPacket::PACKET_TYPE:
		{
			network::ConnectToNetplayPacket packet;
			if (!evaluation.readPacket(packet))
				return false;

			switch (packet.mConnectionType)
			{
				case network::NetplayConnectionType::PUNCHTHROUGH:
				{
					ConnectingPlayer& player = vectorAdd(mConnectingPlayers);
					player.mRemoteAddress = SocketAddress(packet.mConnectToIP, packet.mConnectToPort);
					player.mSessionID = packet.mSessionID;

					sendPunchthroughPacket(player);
					break;
				}

				default:
					break;
			}

			return true;
		}
	}

	return false;
}

void NetplayHost::startGame()
{
	StartGamePacket packet;
	{
		packet.mGameBuildVersion = EngineMain::getDelegate().getAppMetaData().mBuildVersionNumber;
		packet.mTransferMode = 0;
		packet.mGameMode = 0;
		packet.mFirstFrameNumber = 0;
		packet.mSessionID = mSessionID;

		const uint64* rngState = Application::instance().getSimulation().getSimulationState().getRandomNumberGenerator().accessState();
		for (int k = 0; k < 4; ++k)
			packet.mRNGState[k] = rngState[k];

		VectorBinarySerializer serializer(false, packet.mSerializedGameSettings);
		EngineMain::getDelegate().serializeGameSettings(serializer);

		rebuildNicknameList(packet.mPlayerNicknames);
	}

	for (PlayerConnection* connection : mPlayerConnections)
	{
		connection->sendPacket(packet, NetConnection::SendFlags::NONE, &connection->mStartGamePacketID);
	}

	mInputHistory.clear();
	mInputChecksum = rmx::startFNV1a_32();
	mRegularInputChecksum = mInputChecksum;
	mRegularChecksumFrameNumber = 0;
	mNicknamesDirty = true;

	mHostState = HostState::GAME_RUNNING;

	EngineMain::getDelegate().onStartNetplayGame(true);
}

void NetplayHost::onFrameUpdate(ControlsIn& controlsIn, uint32 frameNumber)
{
	if (mFreeRoamMode || mHostState != HostState::GAME_RUNNING)
		return;

	std::vector<PlayerConnection*> activeConnections;
	for (PlayerConnection* playerConnection : mPlayerConnections)
	{
		if (playerConnection == nullptr)
			continue;

		if (playerConnection->getState() == NetConnection::State::CONNECTED)
		{
			activeConnections.push_back(playerConnection);
		}
		else if (playerConnection->mPlayerIndex > 0 && playerConnection->mPlayerIndex < MAX_PLAYERS)
		{
			// Never call destroyNetConnection directly here: ConnectionManager owns its lifetime.
			// Just zero stale inputs so the character stays safe until ConnectionManager cleans it up.
			playerConnection->mLastReceivedInput = 0;
		}
	}

	// Add new frame to the history
	{
		mInputHistory.emplace_back();
		InputFrame& newInputFrame = mInputHistory.back();

		// Host's local input (player 1)
		newInputFrame.mInputsByPlayer[0] = controlsIn.getInputFromController(0);

		// Last received input from each active client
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

	// Apply input locally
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

	if (mNicknamesDirty || (frameNumber % 300) == 0)
	{
		packet.mPacketFlags |= netplay_mp::FLAG_HAS_NICKNAMES;
		rebuildNicknameList(packet.mPlayerNicknames);
		mNicknamesDirty = false;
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

			// Update client nickname when included
			if ((packet.mPacketFlags & netplay_mp::FLAG_HAS_NICKNAMES) != 0 && !packet.mPlayerNickname.empty())
			{
				if (connection.mNickname != packet.mPlayerNickname)
				{
					connection.mNickname = packet.mPlayerNickname;
					if (connection.mPlayerIndex > 0 && connection.mPlayerIndex < MAX_PLAYERS)
					{
						mPlayerNicknames[connection.mPlayerIndex] = connection.mNickname;
						mNicknamesDirty = true;
					}
				}
			}

			if (!packet.mInputs.empty() && packet.mFrameNumber > connection.mLastReceivedFrameNumber)
			{
				// Backfill any missing frames into recent input history (helps with mobile packet loss)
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

		case PlayerAvatarStatePacket::PACKET_TYPE:
		{
			PlayerAvatarStatePacket packet;
			if (!evaluation.readPacket(packet))
				return false;

			PlayerConnection& connection = static_cast<PlayerConnection&>(evaluation.mConnection);
			if (connection.mPlayerIndex > 0 && connection.mPlayerIndex < MAX_PLAYERS)
			{
				netplay_mp::AvatarState& avatar = mRemoteAvatars[connection.mPlayerIndex];
				avatar.mValid = true;
				avatar.mPlayerIndex = connection.mPlayerIndex;
				avatar.mCharacter = packet.mCharacter;
				avatar.mZoneAndAct = packet.mZoneAndAct;
				avatar.mFrameCounter = packet.mFrameCounter;
				avatar.mPosX = packet.mPosX;
				avatar.mPosY = packet.mPosY;
				avatar.mSprite = packet.mSprite;
				avatar.mRotation = packet.mRotation;
				avatar.mMoveDirection = packet.mMoveDirection;
				avatar.mFlags = packet.mFlags;
				avatar.mAgeFrames = 0;
				++mAvatarPacketsReceived;

				const bool hasNick = ((packet.mFlags & netplay_mp::AVATAR_FLAG_HAS_NICKNAME) != 0 && !packet.mNickname.empty());
				if (hasNick)
				{
					connection.mNickname = packet.mNickname;
					mPlayerNicknames[connection.mPlayerIndex] = packet.mNickname;
				}

				// Stamp authoritative slot index and relay to all other connected clients
				packet.mPlayerIndex = connection.mPlayerIndex;
				for (PlayerConnection* other : mPlayerConnections)
				{
					if (other != nullptr && other != &connection && other->getState() == NetConnection::State::CONNECTED)
					{
						if (hasNick)
							other->sendPacket(packet, NetConnection::SendFlags::NONE);
						else
							other->sendPacket(packet, NetConnection::SendFlags::UNRELIABLE);
					}
				}
			}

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

void NetplayHost::sendPunchthroughPacket(ConnectingPlayer& player)
{
	network::PunchthroughConnectionlessPacket punchthroughPacket;
	punchthroughPacket.mQueryID = static_cast<uint32>(player.mSessionID);
	punchthroughPacket.mSenderReceivedPackets = false;

	mConnectionManager.sendConnectionlessLowLevelPacket(punchthroughPacket, player.mRemoteAddress, 0, 0);

	++player.mSentPackets;
	player.mSendTimer = 0.0f;
}
