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
	static inline const int MAX_PLAYERS = 3;	// Needs to be inline, or the Android build fails

	enum class State
	{
		NONE,				// Not started anything yet
		CONNECT_TO_SERVER,	// Unused (kept for compatibility)
		REGISTERED,			// Unused
		CONNECT_TO_HOST,	// Waiting for Wi-Fi / LAN connection to host
		CONNECTED,			// Connected, waiting for Host to press INICIAR PARTIDA
		GAME_RUNNING,		// Lockstep match running
		FAILED
	};

	enum class ModCheckState
	{
		NONE,
		CHECKING,
		OK,
		REJECTED
	};

	struct HostConnection : public NetConnection
	{
		// Nothing here yet
	};

public:
	NetplayClient(ConnectionManager& connectionManager, NetplayManager& netplayManager);
	~NetplayClient();

	inline State getState() const											{ return mState; }
	inline ModCheckState getModCheckState() const							{ return mModCheckState; }
	inline const HostConnection& getHostConnection() const					{ return mHostConnection; }
	inline const SocketAddress& getReceivedPunchthroughPacketSender() const	{ return mReceivedPunchthroughPacketSender; }
	inline int getCurrentLatency() const									{ return mCurrentLatency; }
	inline bool isHostPaused() const										{ return mHostPaused; }
	inline bool hasDesyncWarning() const									{ return mDesyncDetected; }
	inline const std::string& getFailReason() const							{ return mFailReason; }
	inline float getConnectTimer() const									{ return mConnectTimer; }
	inline uint8 getGameMode() const										{ return mGameMode; }
	inline int getLobbyConnectedPlayers() const								{ return mLobbyConnectedPlayers; }
	inline uint8 getLobbyGameMode() const									{ return mLobbyGameMode; }

	bool consumePendingGameStart(uint8& outGameMode);

	// Kept as no-op stub so NetplayManager.cpp compiles without modification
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
	void sendModCheckRequest();
	void startGame(const StartGamePacket& packet);

private:
	ConnectionManager& mConnectionManager;
	NetplayManager& mNetplayManager;
	HostConnection mHostConnection;
	State mState = State::NONE;
	ModCheckState mModCheckState = ModCheckState::NONE;

	SocketAddress mReceivedPunchthroughPacketSender;

	std::string mFailReason;
	float mConnectTimer = 0.0f;
	float mLobbyPingTimer = 0.0f;
	float mModCheckTimer = 0.0f;
	uint64 mLocalModsHash = 0;
	bool mPendingDisconnect = false;
	uint8 mGameMode = netplay_mp::GAME_MODE_NORMAL;
	uint8 mLobbyGameMode = netplay_mp::GAME_MODE_NORMAL;
	int mLobbyConnectedPlayers = 1;
	bool mPendingGameStart = false;
	bool mHostPaused = false;
	bool mDesyncDetected = false;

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
