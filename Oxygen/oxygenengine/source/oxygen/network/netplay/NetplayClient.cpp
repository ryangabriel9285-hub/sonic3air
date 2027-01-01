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
#include "oxygen/network/EngineServerClient.h"
#include "oxygen/application/Application.h"
#include "oxygen/application/input/ControlsIn.h"
#include "oxygen/simulation/Simulation.h"
#include "oxygen/simulation/SimulationState.h"

#include "oxygen_netcore/serverclient/NetplaySetupPackets.h"
#include "oxygen_netcore/serverclient/Packets.h"


NetplayClient::NetplayClient(ConnectionManager& connectionManager, NetplayManager& netplayManager) :
	mConnectionManager(connectionManager),
	mNetplayManager(netplayManager)
{
	mRoomCode = "SALA-MP-01";
	mLocalNickname = "Player";
}

NetplayClient::~NetplayClient()
{
	if (mState == State::GAME_RUNNING)
	{
		EngineMain::getDelegate().onStopNetplayGame(false);
	}
	mHostConnection.clear();
}

void NetplayClient::setRoomCode(std::string_view roomCode)
{
	mRoomCode = std::string(roomCode.substr(0, 32));
}

void NetplayClient::setLocalNickname(std::string_view nickname)
{
	mLocalNickname = std::string(nickname.substr(0, netplay_mp::MAX_NICKNAME_LENGTH));
	if (mLocalNickname.empty())
		mLocalNickname = "Player";
	mNicknameDirty = true;
}

void NetplayClient::setFreeRoamMode(bool enabled)
{
	mFreeRoamMode = enabled;
	if (enabled)
	{
		mAvatarPacketsReceived = 0;
		for (int i = 0; i < MAX_PLAYERS; ++i)
			mRemoteAvatars[i] = netplay_mp::AvatarState();
	}
}

const std::string& NetplayClient::getPlayerNickname(int playerIndex) const
{
	static const std::string EMPTY_STRING;
	if (playerIndex < 0 || playerIndex >= MAX_PLAYERS)
		return EMPTY_STRING;
	return mPlayerNicknames[playerIndex];
}

const netplay_mp::AvatarState& NetplayClient::getRemoteAvatar(int playerIndex) const
{
	static const netplay_mp::AvatarState EMPTY_AVATAR;
	if (playerIndex < 0 || playerIndex >= MAX_PLAYERS)
		return EMPTY_AVATAR;
	return mRemoteAvatars[playerIndex];
}

void NetplayClient::sendLocalAvatarState(const netplay_mp::AvatarState& state, bool reliable)
{
	if (!mFreeRoamMode || mHostConnection.getState() != NetConnection::State::CONNECTED)
		return;

	PlayerAvatarStatePacket packet;
	packet.mPlayerIndex = 0;	// Host stamps our authoritative slot index before relaying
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

	if (reliable)
		mHostConnection.sendPacket(packet, NetConnection::SendFlags::NONE);
	else
		mHostConnection.sendPacket(packet, NetConnection::SendFlags::UNRELIABLE);
}

void NetplayClient::tickRemoteAvatars()
{
	for (int i = 0; i < MAX_PLAYERS; ++i)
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

uint64 NetplayClient::computeSessionID() const
{
	std::string seed = "s3air-mp-room-" + mRoomCode;
	uint64 hash = rmx::getMurmur2_64(seed);
	if (hash == 0)
		hash = 0x12345;
	return hash;
}

void NetplayClient::joinViaServer()
{
	mFailReason.clear();
	mConnectTimer = 0.0f;
	EngineServerClient::instance().connectToServer();
	mState = State::CONNECT_TO_SERVER;
}

void NetplayClient::connectDirectlyToHost(std::string_view ip, uint16 port)
{
	mHostConnection.clear();
	mFailReason.clear();
	mConnectTimer = 0.0f;
	mHostConnection.startConnectTo(mConnectionManager, SocketAddress(ip, port));
	mState = State::CONNECT_TO_HOST;
}

void NetplayClient::updateConnection(float deltaSeconds)
{
	EngineServerClient& engineServerClient = EngineServerClient::instance();

	switch (mState)
	{
		case State::CONNECT_TO_SERVER:
		{
			mConnectTimer += deltaSeconds;
			engineServerClient.connectToServer();

			if (mConnectTimer >= 12.0f)
			{
				mFailReason = "Servidor indisponivel (use WI-FI/LAN)";
				mState = State::FAILED;
				break;
			}

			if (!engineServerClient.hasReceivedServerFeatures() || mNetplayManager.getExternalAddressQuery().mOwnExternalIP.empty())
				break;

			mRegistrationRequest = network::RegisterForNetplayRequest();
			mRegistrationRequest.mQuery.mIsHost = false;
			mRegistrationRequest.mQuery.mSessionID = computeSessionID();
			mRegistrationRequest.mQuery.mGameSocketExternalIP = mNetplayManager.getExternalAddressQuery().mOwnExternalIP;
			mRegistrationRequest.mQuery.mGameSocketExternalPort = mNetplayManager.getExternalAddressQuery().mOwnExternalPort;
			engineServerClient.getServerConnection().sendRequest(mRegistrationRequest);

			mConnectTimer = 0.0f;
			mState = State::REGISTERED;
			break;
		}

		case State::REGISTERED:
		{
			if (mRegistrationRequest.hasResponse())
			{
				if (!mRegistrationRequest.mResponse.mSuccess)
				{
					mFailReason = "Sala nao encontrada (use WI-FI/LAN)";
					mState = State::FAILED;
					break;
				}
			}
			break;
		}

		case State::CONNECT_TO_HOST:
		{
			mConnectTimer += deltaSeconds;
			const NetConnection::State connState = mHostConnection.getState();
			if (connState == NetConnection::State::CONNECTED)
			{
				mFailReason.clear();
				mState = State::CONNECTED;
			}
			else if (connState == NetConnection::State::DISCONNECTED)
			{
				mFailReason = "Host recusou ou encerrou";
				mState = State::FAILED;
			}
			else if (mConnectTimer >= 12.0f)
			{
				mFailReason = "Tempo esgotado (verifique IP/porta)";
				mState = State::FAILED;
			}
			break;
		}

		default:
			break;
	}
}

bool NetplayClient::onReceivedGameServerPacket(ReceivedPacketEvaluation& evaluation)
{
	switch (evaluation.mPacketType)
	{
		case network::ConnectToNetplayPacket::PACKET_TYPE:
		{
			network::ConnectToNetplayPacket packet;
			if (!evaluation.readPacket(packet))
				return false;

			mHostConnection.startConnectTo(mConnectionManager, SocketAddress(packet.mConnectToIP, packet.mConnectToPort));
			mState = State::CONNECT_TO_HOST;
			return true;
		}
	}

	return false;
}

bool NetplayClient::canBeginNextFrame(uint32 frameNumber)
{
	if (mFreeRoamMode)
		return true;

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
	if (mFreeRoamMode || mHostConnection.getState() != NetConnection::State::CONNECTED)
		return;

	// Save redundant history of local inputs so Wi-Fi/4G packet loss doesn't drop button presses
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

		if (mNicknameDirty || frameNumber < 120 || (frameNumber % 120) == 0)
		{
			packet.mPacketFlags |= netplay_mp::FLAG_HAS_NICKNAMES;
			packet.mPlayerNickname = mLocalNickname;
			mNicknameDirty = false;
		}

		mHostConnection.sendPacket(packet, NetConnection::SendFlags::UNRELIABLE);
	}

	// Inject synchronized inputs received from host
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

			if ((packet.mPacketFlags & netplay_mp::FLAG_HAS_NICKNAMES) != 0)
			{
				for (int i = 0; i < MAX_PLAYERS; ++i)
				{
					mPlayerNicknames[i] = (i < static_cast<int>(packet.mPlayerNicknames.size()))
						? packet.mPlayerNicknames[i]
						: std::string();
				}
			}

			if ((packet.mPacketFlags & netplay_mp::FLAG_HAS_CHECKSUM) != 0)
			{
				if (mRegularChecksumFrameNumber > 0 && static_cast<uint32>(mRegularChecksumFrameNumber) == packet.mHostChecksumFrame)
				{
					if (mRegularInputChecksum != packet.mHostChecksum)
					{
						// Do NOT call RMX_ERROR here: on Android it opens a blocking AlertDialog that freezes the client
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
				// Do NOT call RMX_ERROR here: on Android it opens a blocking AlertDialog that causes worse desync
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

		case PlayerAvatarStatePacket::PACKET_TYPE:
		{
			PlayerAvatarStatePacket packet;
			if (!evaluation.readPacket(packet))
				return false;

			if (packet.mPlayerIndex < MAX_PLAYERS)
			{
				netplay_mp::AvatarState& avatar = mRemoteAvatars[packet.mPlayerIndex];
				avatar.mValid = true;
				avatar.mPlayerIndex = packet.mPlayerIndex;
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

				if ((packet.mFlags & netplay_mp::AVATAR_FLAG_HAS_NICKNAME) != 0 && !packet.mNickname.empty())
				{
					mPlayerNicknames[packet.mPlayerIndex] = packet.mNickname;
				}
			}
			return true;
		}
	}

	return false;
}

bool NetplayClient::onReceivedConnectionlessPacket(ConnectionlessPacketEvaluation& evaluation)
{
	switch (evaluation.mLowLevelSignature)
	{
		case network::PunchthroughConnectionlessPacket::SIGNATURE:
		{
			network::PunchthroughConnectionlessPacket packet;
			if (!packet.serializePacket(evaluation.mSerializer, 1))
				return false;

			mReceivedPunchthroughPacketSender = evaluation.mSenderAddress;
			return true;
		}
	}

	return false;
}

uint32 NetplayClient::getRegularInputChecksum(int& outFrameNumber) const
{
	outFrameNumber = mRegularChecksumFrameNumber;
	return mRegularInputChecksum;
}

void NetplayClient::startGame(const StartGamePacket& packet)
{
	uint64* rngState = Application::instance().getSimulation().getSimulationState().getRandomNumberGenerator().accessState();
	for (int k = 0; k < 4; ++k)
		rngState[k] = packet.mRNGState[k];

	if (!packet.mSerializedGameSettings.empty())
	{
		VectorBinarySerializer serializer(true, packet.mSerializedGameSettings);
		EngineMain::getDelegate().serializeGameSettings(serializer);
	}

	for (int i = 0; i < MAX_PLAYERS; ++i)
	{
		mPlayerNicknames[i] = (i < static_cast<int>(packet.mPlayerNicknames.size()))
			? packet.mPlayerNicknames[i]
			: std::string();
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
	mNicknameDirty = true;

	mFreeRoamMode = false;
	mState = State::GAME_RUNNING;

	EngineMain::getDelegate().onStartNetplayGame(false);
}
