/*
*	Part of the Oxygen Engine / Sonic 3 A.I.R. software distribution.
*	Copyright (C) 2017-2026 by Eukaryot
*
*	Published under the GNU GPLv3 open source software license, see license.txt
*	or https://www.gnu.org/licenses/gpl-3.0.en.html
*/

#pragma once

#include "oxygen_netcore/network/ConnectionListener.h"
#include "oxygen_netcore/network/NetConnection.h"
#include "oxygen_netcore/serverclient/NetplaySetupPackets.h"

#include "oxygen/network/netplay/NetplayPackets.h"

class ControlsIn;
class NetplayManager;
struct StartGamePacket;


class NetplayClient
{
public:
	static inline const int MAX_PLAYERS = 4;	// Needs to be inline, or the Android build fails for some reason

	enum class State
	{
		NONE,				// Not started anything yet
		CONNECT_TO_SERVER,	// Waiting for a game server connection
		REGISTERED,			// Sent registration to game server, now waiting for a "ConnectToNetplayPacket"
		CONNECT_TO_HOST,	// Waiting for connection to host
		CONNECTED,			// Connection to host established
		GAME_RUNNING,		// Game running
		FAILED
	};

	struct HostConnection : public NetConnection
	{
		// Nothing here yet
	};

public:
	NetplayClient(ConnectionManager& connectionManager, NetplayManager& netplayManager);
	~NetplayClient();

	inline State getState() const											{ return mState; }
	inline const HostConnection& getHostConnection() const					{ return mHostConnection; }
	inline const SocketAddress& getReceivedPunchthroughPacketSender() const	{ return mReceivedPunchthroughPacketSender; }
	inline int getCurrentLatency() const									{ return mCurrentLatency; }
	inline bool isHostPaused() const										{ return mHostPaused; }
	inline bool hasDesyncWarning() const									{ return mDesyncDetected; }
	inline const std::string& getFailReason() const							{ return mFailReason; }
	inline float getConnectTimer() const									{ return mConnectTimer; }

	void setRoomCode(std::string_view roomCode);
	void setLocalNickname(std::string_view nickname);
	void setFreeRoamMode(bool enabled);
	inline bool isFreeRoamMode() const { return mFreeRoamMode; }
	const std::string& getPlayerNickname(int playerIndex) const;
	const netplay_mp::AvatarState& getRemoteAvatar(int playerIndex) const;
	void sendLocalAvatarState(const netplay_mp::AvatarState& state, bool reliable = false);
	void tickRemoteAvatars();
	inline uint32 getAvatarPacketsReceived() const { return mAvatarPacketsReceived; }

	void joinViaServer();
	void connectDirectlyToHost(std::string_view ip, uint16 port);

	void updateConnection(float deltaSeconds);
	bool onReceivedGameServerPacket(ReceivedPacketEvaluation& evaluation);

	bool canBeginNextFrame(uint32 frameNumber);
	void onFrameUpdate(ControlsIn& controlsIn, uint32 frameNumber);
	bool onReceivedPacket(ReceivedPacketEvaluation& evaluation);
	bool onReceivedConnectionlessPacket(ConnectionlessPacketEvaluation& evaluation);

	uint32 getRegularInputChecksum(int& outFrameNumber) const;

private:
	struct ReceivedFrame
	{
		uint16 mInputsByPlayer[MAX_PLAYERS] = { 0 };
	};

private:
	uint64 computeSessionID() const;
	void startGame(const StartGamePacket& packet);

private:
	ConnectionManager& mConnectionManager;
	NetplayManager& mNetplayManager;
	HostConnection mHostConnection;
	State mState = State::NONE;

	network::RegisterForNetplayRequest mRegistrationRequest;
	SocketAddress mReceivedPunchthroughPacketSender;

	std::string mRoomCode = "SALA-MP-01";
	std::string mLocalNickname = "Player";
	std::string mPlayerNicknames[MAX_PLAYERS];
	std::string mFailReason;
	float mConnectTimer = 0.0f;
	bool mNicknameDirty = true;
	bool mFreeRoamMode = true;
	bool mHostPaused = false;
	bool mDesyncDetected = false;

	netplay_mp::AvatarState mRemoteAvatars[MAX_PLAYERS];
	uint32 mAvatarPacketsReceived = 0;
	std::deque<uint16> mLocalInputHistory;
	std::deque<ReceivedFrame> mReceivedFrames;
	uint32 mNextFrameNumber = 0;
	int mCurrentLatency = 0;
	bool mHasReceivedAnyGamePacket = false;
	int mStallFrameChecks = 0;

	uint32 mInputChecksum = 0;
	uint32 mRegularInputChecksum = 0;
	int mRegularChecksumFrameNumber = 0;
};
