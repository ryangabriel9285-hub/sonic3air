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


class NetplayHost
{
public:
	static const int MAX_PLAYERS = 3;	// P1 Host, P2 Client, P3 Client (ou Knuckles IA em 2P)

	enum class HostState
	{
		NONE,				// Idle / Wi-Fi LAN waiting for players
		CONNECT_TO_SERVER,	// Unused (kept for ABI compatibility with NetplayManager)
		REGISTERED,			// Unused
		GAME_RUNNING,		// Lockstep match running
		FAILED
	};

	struct ConnectingPlayer
	{
		SocketAddress mRemoteAddress;
		uint64 mSessionID = 0;
		int mSentPackets = 0;
		float mSendTimer = 0.0f;
	};

	struct PlayerConnection : public NetConnection
	{
		uint8 mPlayerIndex = 0;
		uint32 mStartGamePacketID = 0;
		uint32 mLastReceivedFrameNumber = 0;
		uint16 mLastReceivedInput = 0;
		int mCurrentLatency = 0;
		bool mModsVerified = false;
		bool mModCheckRejected = false;
	};

	struct InputFrame
	{
		uint16 mInputsByPlayer[MAX_PLAYERS] = { 0 };
	};

public:
	NetplayHost(ConnectionManager& connectionManager, NetplayManager& netplayManager);
	~NetplayHost();

	inline HostState getHostState() const  { return mHostState; }
	inline const std::vector<PlayerConnection*>& getPlayerConnections() const  { return mPlayerConnections; }

	void setGameplayPaused(bool paused);
	void setSelectedGameMode(uint8 gameMode);
	inline uint8 getSelectedGameMode() const { return mSelectedGameMode; }
	int getConnectedClientCount() const;
	int getPendingClientCount() const;
	inline const std::string& getFailReason() const { return mFailReason; }
	inline const std::string& getLastModMismatchText() const { return mLastModMismatchText; }
	uint64 getSessionID() const { return mSessionID; }

	// Kept as no-op stub so NetplayManager.cpp compiles without modification
	void registerAtServer();

	NetConnection* createNetConnection(const SocketAddress& senderAddress);
	void destroyNetConnection(NetConnection& connection);

	void updateConnection(float deltaSeconds);
	bool onReceivedGameServerPacket(ReceivedPacketEvaluation& evaluation);

	void startGame(uint8 gameMode = netplay_mp::GAME_MODE_NORMAL);

	void onFrameUpdate(ControlsIn& controlsIn, uint32 frameNumber);
	bool onReceivedPacket(ReceivedPacketEvaluation& evaluation);

	uint32 getRegularInputChecksum(int& outFrameNumber) const;

private:
	uint8 findFreePlayerIndex() const;
	uint64 computeSessionID() const;

private:
	ConnectionManager& mConnectionManager;
	NetplayManager& mNetplayManager;
	HostState mHostState = HostState::NONE;

	uint64 mSessionID = 0;
	uint8 mSelectedGameMode = netplay_mp::GAME_MODE_NORMAL;
	std::string mFailReason;
	std::string mLastModMismatchText;
	bool mIsPaused = false;

	std::vector<PlayerConnection*> mPlayerConnections;
	std::deque<InputFrame> mInputHistory;
	float mLobbyBroadcastTimer = 0.0f;

	uint32 mInputChecksum = 0;
	uint32 mRegularInputChecksum = 0;
	int mRegularChecksumFrameNumber = 0;
};
