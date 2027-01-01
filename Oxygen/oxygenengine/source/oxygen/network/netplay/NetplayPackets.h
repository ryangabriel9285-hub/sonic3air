/*
*	Part of the Oxygen Engine / Sonic 3 A.I.R. software distribution.
*	Copyright (C) 2017-2026 by Eukaryot
*
*	Published under the GNU GPLv3 open source software license, see license.txt
*	or https://www.gnu.org/licenses/gpl-3.0.en.html
*
*	Modificado para Netplay MP (Sonic 3 A.I.R. MP):
*	- Serializacao segura com limite de tamanho (evita std::bad_alloc)
*	- Suporte opcional a nicknames, room ID dinamico e checksum do host
*/

#pragma once

#include "oxygen_netcore/network/HighLevelPacketBase.h"


namespace netplay_mp
{
	static const uint8 MAX_PLAYERS_LIMIT = 4;
	static const uint8 MAX_HOST_HISTORY_FRAMES = 60;
	static const uint8 MAX_CLIENT_REDUNDANT_FRAMES = 16;
	static const uint8 MAX_NICKNAME_LENGTH = 24;

	static const uint8 GAMEPLAY_STATE_RUNNING = 1;
	static const uint8 GAMEPLAY_STATE_PAUSED = 2;

	static const uint8 FLAG_HAS_NICKNAMES = 0x01;
	static const uint8 FLAG_HAS_CHECKSUM = 0x02;

	static const uint8 AVATAR_FLAG_FLIP_X         = 0x01;
	static const uint8 AVATAR_FLAG_FLIP_Y         = 0x02;
	static const uint8 AVATAR_FLAG_PRIORITY       = 0x04;
	static const uint8 AVATAR_FLAG_LAYER          = 0x08;
	static const uint8 AVATAR_FLAG_ACT_TRANSITION = 0x10;
	static const uint8 AVATAR_FLAG_HAS_NICKNAME   = 0x20;

	struct AvatarState
	{
		bool mValid = false;
		uint8 mPlayerIndex = 0;
		uint8 mCharacter = 0;
		uint16 mZoneAndAct = 0xffff;
		uint16 mFrameCounter = 0;
		int16 mPosX = 0;
		int16 mPosY = 0;
		uint16 mSprite = 0;
		uint8 mRotation = 0;
		uint8 mMoveDirection = 0;
		uint8 mFlags = 0;
		uint16 mAgeFrames = 0;
	};

	inline void serializeStringSafe(VectorBinarySerializer& serializer, std::string& value, uint8 maxLen = MAX_NICKNAME_LENGTH)
	{
		if (serializer.isReading())
		{
			uint8 length = 0;
			serializer.serialize(length);
			if (length > maxLen)
			{
				serializer.setError();
				return;
			}
			value.clear();
			value.reserve(length);
			for (uint8 i = 0; i < length; ++i)
			{
				uint8 ch = 0;
				serializer.serialize(ch);
				if (ch >= 0x20 && ch <= 0x7e)
				{
					value.push_back(static_cast<char>(ch));
				}
			}
		}
		else
		{
			const uint8 length = static_cast<uint8>(std::min<size_t>(value.size(), maxLen));
			uint8 writtenLen = length;
			serializer.serialize(writtenLen);
			for (uint8 i = 0; i < length; ++i)
			{
				uint8 ch = static_cast<uint8>(value[i]);
				serializer.serialize(ch);
			}
		}
	}
}


// Sent from host to clients
struct StartGamePacket : public highlevel::PacketBase
{
	HIGHLEVEL_PACKET_DEFINE_PACKET_TYPE("StartGamePacket");

	static const uint8 PACKET_VERSION = 2;

	uint8 mPacketVersion = PACKET_VERSION;
	uint32 mGameBuildVersion = 0;
	uint8 mTransferMode = 0;
	uint8 mGameMode = 0;
	uint32 mFirstFrameNumber = 0;
	uint64 mRNGState[4] = { 0 };
	uint64 mSessionID = 0;

	std::vector<uint8> mSerializedGameSettings;
	std::vector<std::string> mPlayerNicknames;

	virtual void serializeContent(VectorBinarySerializer& serializer, uint8 protocolVersion) override
	{
		serializer.serialize(mPacketVersion);
		if (serializer.isReading() && mPacketVersion != PACKET_VERSION)
		{
			serializer.setError();
			return;
		}

		serializer.serialize(mGameBuildVersion);
		serializer.serialize(mTransferMode);
		serializer.serialize(mGameMode);
		serializer.serialize(mFirstFrameNumber);

		for (int k = 0; k < 4; ++k)
			serializer.serialize(mRNGState[k]);

		serializer.serialize(mSessionID);
		serializer.serializeData(mSerializedGameSettings);

		uint8 nickCount = static_cast<uint8>(std::min<size_t>(mPlayerNicknames.size(), netplay_mp::MAX_PLAYERS_LIMIT));
		serializer.serialize(nickCount);
		if (serializer.isReading())
		{
			if (nickCount > netplay_mp::MAX_PLAYERS_LIMIT)
			{
				serializer.setError();
				return;
			}
			mPlayerNicknames.resize(nickCount);
		}
		for (uint8 i = 0; i < nickCount; ++i)
		{
			netplay_mp::serializeStringSafe(serializer, mPlayerNicknames[i]);
		}
	}
};


// Sent from host to clients
struct GameStateIncrementPacket : public highlevel::PacketBase
{
	HIGHLEVEL_PACKET_DEFINE_PACKET_TYPE("GameStateIncrementPacket");

	uint8 mGameplayState = netplay_mp::GAMEPLAY_STATE_RUNNING;
	uint8 mPacketFlags = 0;
	uint32 mFrameNumber = 0;		// Most recent frame number
	uint8 mNumFrames = 0;
	uint8 mNumPlayers = 0;
	std::vector<uint16> mInputs;	// One input per player and frame (player inputs are packed together, forming one frame)
	uint32 mLastClientReceivedFrame = 0;

	// Optional sync fields controlled by mPacketFlags
	uint32 mHostChecksum = 0;
	uint32 mHostChecksumFrame = 0;
	std::vector<std::string> mPlayerNicknames;

	virtual void serializeContent(VectorBinarySerializer& serializer, uint8 protocolVersion) override
	{
		serializer.serialize(mGameplayState);
		serializer.serialize(mPacketFlags);
		serializer.serialize(mFrameNumber);
		serializer.serialize(mNumFrames);
		serializer.serialize(mNumPlayers);

		if (serializer.isReading())
		{
			if (mNumPlayers == 0 || mNumPlayers > netplay_mp::MAX_PLAYERS_LIMIT || mNumFrames > netplay_mp::MAX_HOST_HISTORY_FRAMES)
			{
				serializer.setError();
				return;
			}
			mInputs.resize(static_cast<size_t>(mNumFrames) * static_cast<size_t>(mNumPlayers));
		}

		for (uint16& inputs : mInputs)
			serializer.serialize(inputs);

		serializer.serialize(mLastClientReceivedFrame);

		if ((mPacketFlags & netplay_mp::FLAG_HAS_CHECKSUM) != 0)
		{
			serializer.serialize(mHostChecksum);
			serializer.serialize(mHostChecksumFrame);
		}

		if ((mPacketFlags & netplay_mp::FLAG_HAS_NICKNAMES) != 0)
		{
			uint8 nickCount = static_cast<uint8>(std::min<size_t>(mPlayerNicknames.size(), netplay_mp::MAX_PLAYERS_LIMIT));
			serializer.serialize(nickCount);
			if (serializer.isReading())
			{
				if (nickCount > netplay_mp::MAX_PLAYERS_LIMIT)
				{
					serializer.setError();
					return;
				}
				mPlayerNicknames.resize(nickCount);
			}
			for (uint8 i = 0; i < nickCount; ++i)
			{
				netplay_mp::serializeStringSafe(serializer, mPlayerNicknames[i]);
			}
		}
	}
};


// Sent from clients to host
struct PlayerInputIncrementPacket : public highlevel::PacketBase
{
	HIGHLEVEL_PACKET_DEFINE_PACKET_TYPE("PlayerInputIncrementPacket");

	uint32 mFrameNumber = 0;		// Most recent frame number
	uint8 mNumFrames = 0;
	uint8 mPacketFlags = 0;
	std::vector<uint16> mInputs;	// Oldest -> newest inputs for UDP redundancy
	std::string mPlayerNickname;

	virtual void serializeContent(VectorBinarySerializer& serializer, uint8 protocolVersion) override
	{
		serializer.serialize(mFrameNumber);
		serializer.serialize(mNumFrames);
		serializer.serialize(mPacketFlags);

		if (serializer.isReading())
		{
			if (mNumFrames > netplay_mp::MAX_CLIENT_REDUNDANT_FRAMES)
			{
				serializer.setError();
				return;
			}
			mInputs.resize(mNumFrames);
		}

		for (uint16& inputs : mInputs)
			serializer.serialize(inputs);

		if ((mPacketFlags & netplay_mp::FLAG_HAS_NICKNAMES) != 0)
		{
			netplay_mp::serializeStringSafe(serializer, mPlayerNickname);
		}
	}
};


// Bidirectional in CO-OP LIVRE mode (independent camera + avatar sync, ~15 bytes UDP payload)
struct PlayerAvatarStatePacket : public highlevel::PacketBase
{
	HIGHLEVEL_PACKET_DEFINE_PACKET_TYPE("PlayerAvatarStatePacket");

	uint8 mPlayerIndex = 0;
	uint8 mCharacter = 0;
	uint16 mZoneAndAct = 0xffff;
	uint16 mFrameCounter = 0;
	int16 mPosX = 0;
	int16 mPosY = 0;
	uint16 mSprite = 0;
	uint8 mRotation = 0;
	uint8 mMoveDirection = 0;
	uint8 mFlags = 0;
	std::string mNickname;

	virtual void serializeContent(VectorBinarySerializer& serializer, uint8 protocolVersion) override
	{
		serializer.serialize(mPlayerIndex);
		serializer.serialize(mCharacter);
		serializer.serialize(mZoneAndAct);
		serializer.serialize(mFrameCounter);
		serializer.serialize(mPosX);
		serializer.serialize(mPosY);
		serializer.serialize(mSprite);
		serializer.serialize(mRotation);
		serializer.serialize(mMoveDirection);
		serializer.serialize(mFlags);

		if (serializer.isReading() && mPlayerIndex >= netplay_mp::MAX_PLAYERS_LIMIT)
		{
			serializer.setError();
			return;
		}

		if ((mFlags & netplay_mp::AVATAR_FLAG_HAS_NICKNAME) != 0)
		{
			netplay_mp::serializeStringSafe(serializer, mNickname);
		}
	}
};
