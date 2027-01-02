/*
*	Part of the Oxygen Engine / Sonic 3 A.I.R. software distribution.
*	Copyright (C) 2017-2026 by Eukaryot
*
*	Published under the GNU GPLv3 open source software license, see license.txt
*	or https://www.gnu.org/licenses/gpl-3.0.en.html
*
*	Modificado para Netplay MP Wi-Fi / LAN (Sonic 3 A.I.R. MP):
*	- Suporte fixo para ate 3 jogadores (P1 Host, P2 Client, P3 Client ou IA Knuckles)
*	- Trava estrita de mods ativos: mesmos mods, nenhum extra e mesma versao exata
*	- Serializacao segura com limite de tamanho (evita std::bad_alloc)
*/

#pragma once

#include "oxygen_netcore/network/HighLevelPacketBase.h"
#include <algorithm>
#include <string>
#include <vector>


namespace netplay_mp
{
	static const uint8 MAX_PLAYERS_LIMIT = 3;
	static const uint8 MAX_HOST_HISTORY_FRAMES = 60;
	static const uint8 MAX_CLIENT_REDUNDANT_FRAMES = 16;

	static const uint8 GAMEPLAY_STATE_RUNNING = 1;
	static const uint8 GAMEPLAY_STATE_PAUSED = 2;

	static const uint8 GAME_MODE_NORMAL = 0;
	static const uint8 GAME_MODE_COMPETITION = 1;

	static const uint8 FLAG_HAS_CHECKSUM = 0x02;

	static const size_t MAX_MOD_LIST_COUNT = 64;
	static const size_t MAX_MOD_PAYLOAD_BYTES = 8192;
	static const size_t MAX_MOD_REASON_BYTES = 240;

	struct ModEntry
	{
		std::string mId;
		std::string mVersion;
		std::string mDisplayName;
	};

	inline std::string sanitizeModField(const std::string& raw, size_t maxLen, bool asciiOnly)
	{
		std::string out;
		out.reserve(std::min(raw.size(), maxLen));
		for (size_t i = 0; i < raw.size() && out.size() < maxLen; ++i)
		{
			const unsigned char c = static_cast<unsigned char>(raw[i]);
			if (c == '\t' || c == '\r' || c == '\n')
			{
				out.push_back(' ');
			}
			else if (asciiOnly)
			{
				if (c >= 0x20 && c <= 0x7e)
					out.push_back(static_cast<char>(c));
			}
			else if (c >= 0x20)
			{
				out.push_back(static_cast<char>(c));
			}
		}
		while (!out.empty() && out.front() == ' ') out.erase(out.begin());
		while (!out.empty() && out.back() == ' ') out.pop_back();
		return out;
	}

	inline void sortAndNormalizeModList(std::vector<ModEntry>& mods)
	{
		for (ModEntry& m : mods)
		{
			m.mId = sanitizeModField(m.mId, 64, false);
			m.mVersion = sanitizeModField(m.mVersion, 24, false);
			m.mDisplayName = sanitizeModField(m.mDisplayName, 36, true);
			if (m.mVersion.empty())
				m.mVersion = "0";
			if (m.mDisplayName.empty())
				m.mDisplayName = sanitizeModField(m.mId, 36, true);
		}
		std::sort(mods.begin(), mods.end(), [](const ModEntry& a, const ModEntry& b)
		{
			if (a.mId != b.mId) return a.mId < b.mId;
			return a.mVersion < b.mVersion;
		});
	}

	inline uint64 computeModsHash(const std::vector<ModEntry>& sortedMods)
	{
		uint64 hash = rmx::startFNV1a_64();
		const uint32 count = static_cast<uint32>(sortedMods.size());
		hash = rmx::addToFNV1a_64(hash, reinterpret_cast<const uint8*>(&count), sizeof(count));
		for (const ModEntry& m : sortedMods)
		{
			if (!m.mId.empty())
				hash = rmx::addToFNV1a_64(hash, reinterpret_cast<const uint8*>(m.mId.data()), m.mId.size());
			const uint8 sep1 = 0x1f;
			hash = rmx::addToFNV1a_64(hash, &sep1, 1);
			if (!m.mVersion.empty())
				hash = rmx::addToFNV1a_64(hash, reinterpret_cast<const uint8*>(m.mVersion.data()), m.mVersion.size());
			const uint8 sep2 = 0x1e;
			hash = rmx::addToFNV1a_64(hash, &sep2, 1);
		}
		return hash;
	}

	inline void encodeModList(const std::vector<ModEntry>& sortedMods, std::vector<uint8>& outBytes)
	{
		outBytes.clear();
		std::string text;
		const size_t limit = std::min(sortedMods.size(), MAX_MOD_LIST_COUNT);
		for (size_t i = 0; i < limit; ++i)
		{
			const ModEntry& m = sortedMods[i];
			std::string line = m.mId + "\t" + m.mVersion + "\t" + m.mDisplayName + "\n";
			if (text.size() + line.size() > MAX_MOD_PAYLOAD_BYTES)
				break;
			text += line;
		}
		outBytes.assign(text.begin(), text.end());
	}

	inline bool decodeModList(const std::vector<uint8>& bytes, std::vector<ModEntry>& outMods)
	{
		outMods.clear();
		if (bytes.size() > MAX_MOD_PAYLOAD_BYTES)
			return false;
		if (bytes.empty())
			return true;

		const std::string text(bytes.begin(), bytes.end());
		size_t start = 0;
		while (start < text.size() && outMods.size() < MAX_MOD_LIST_COUNT)
		{
			size_t lineEnd = text.find('\n', start);
			if (lineEnd == std::string::npos)
				lineEnd = text.size();
			const std::string line = text.substr(start, lineEnd - start);
			start = lineEnd + 1;
			if (line.empty())
				continue;

			const size_t tab1 = line.find('\t');
			if (tab1 == std::string::npos)
				return false;
			const size_t tab2 = line.find('\t', tab1 + 1);

			ModEntry entry;
			entry.mId = line.substr(0, tab1);
			if (tab2 == std::string::npos)
			{
				entry.mVersion = line.substr(tab1 + 1);
				entry.mDisplayName = entry.mId;
			}
			else
			{
				entry.mVersion = line.substr(tab1 + 1, tab2 - tab1 - 1);
				entry.mDisplayName = line.substr(tab2 + 1);
			}
			if (!entry.mId.empty())
				outMods.push_back(entry);
		}
		sortAndNormalizeModList(outMods);
		return true;
	}

	inline bool compareModLists(const std::vector<ModEntry>& hostMods, const std::vector<ModEntry>& clientMods, std::string& outReason)
	{
		outReason.clear();

		// 1) Every mod active on Host must be active on Client with the EXACT same version
		for (const ModEntry& hm : hostMods)
		{
			const ModEntry* found = nullptr;
			for (const ModEntry& cm : clientMods)
			{
				if (cm.mId == hm.mId)
				{
					found = &cm;
					break;
				}
			}
			if (found == nullptr)
			{
				outReason = sanitizeModField("Falta mod: " + hm.mDisplayName + " (v" + hm.mVersion + ")", MAX_MOD_REASON_BYTES, true);
				return false;
			}
			if (found->mVersion != hm.mVersion)
			{
				outReason = sanitizeModField("Versao " + hm.mDisplayName + " (H:" + hm.mVersion + " C:" + found->mVersion + ")", MAX_MOD_REASON_BYTES, true);
				return false;
			}
		}

		// 2) Client must NOT have any extra active mod that the Host does not have
		for (const ModEntry& cm : clientMods)
		{
			bool foundOnHost = false;
			for (const ModEntry& hm : hostMods)
			{
				if (hm.mId == cm.mId)
				{
					foundOnHost = true;
					break;
				}
			}
			if (!foundOnHost)
			{
				outReason = sanitizeModField("Mod extra: " + cm.mDisplayName + " (v" + cm.mVersion + ")", MAX_MOD_REASON_BYTES, true);
				return false;
			}
		}

		// 3) Final count & exact hash check
		if (hostMods.size() != clientMods.size() || computeModsHash(hostMods) != computeModsHash(clientMods))
		{
			outReason = "Lista de mods diferente do Host";
			return false;
		}
		return true;
	}
}


// Sent from host to clients when Host presses INICIAR PARTIDA
struct StartGamePacket : public highlevel::PacketBase
{
	HIGHLEVEL_PACKET_DEFINE_PACKET_TYPE("StartGamePacket");

	static const uint8 PACKET_VERSION = 4;

	uint8 mPacketVersion = PACKET_VERSION;
	uint32 mGameBuildVersion = 0;
	uint8 mTransferMode = 0;
	uint8 mGameMode = netplay_mp::GAME_MODE_NORMAL;	// 0 = Normal Game, 1 = Competition
	uint32 mFirstFrameNumber = 0;
	uint64 mRNGState[4] = { 0 };
	uint64 mSessionID = 0;
	uint64 mModsHash = 0;

	std::vector<uint8> mSerializedGameSettings;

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
		serializer.serialize(mModsHash);
		serializer.serializeData(mSerializedGameSettings);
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
	std::vector<uint16> mInputs;	// One input per player and frame (packed together per frame)
	uint32 mLastClientReceivedFrame = 0;

	// Optional sync fields controlled by mPacketFlags
	uint32 mHostChecksum = 0;
	uint32 mHostChecksumFrame = 0;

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
	}
};


// Lightweight lobby heartbeat (Host -> Clients broadcasts total players & selected mode; Client -> Host keeps NAT/UDP alive)
struct LobbyStatusPacket : public highlevel::PacketBase
{
	HIGHLEVEL_PACKET_DEFINE_PACKET_TYPE("LobbyStatusPacket");

	uint8 mConnectedPlayers = 1;	// Total players in room (1..3 including Host)
	uint8 mGameMode = netplay_mp::GAME_MODE_NORMAL;

	virtual void serializeContent(VectorBinarySerializer& serializer, uint8 protocolVersion) override
	{
		serializer.serialize(mConnectedPlayers);
		serializer.serialize(mGameMode);
	}
};


// Client -> Host: sends exact active mods list (id + version + displayName) before entering the lobby
struct ModCheckRequestPacket : public highlevel::PacketBase
{
	HIGHLEVEL_PACKET_DEFINE_PACKET_TYPE("ModCheckRequestPacket");

	uint64 mModsHash = 0;
	uint8 mModCount = 0;
	std::vector<uint8> mModListBytes;

	virtual void serializeContent(VectorBinarySerializer& serializer, uint8 protocolVersion) override
	{
		serializer.serialize(mModsHash);
		serializer.serialize(mModCount);
		if (serializer.isReading() && mModCount > netplay_mp::MAX_MOD_LIST_COUNT)
		{
			serializer.setError();
			return;
		}
		serializer.serializeData(mModListBytes);
		if (serializer.isReading() && mModListBytes.size() > netplay_mp::MAX_MOD_PAYLOAD_BYTES)
		{
			serializer.setError();
			return;
		}
	}
};


// Host -> Client: accepts (1) or rejects (0) client based on exact mod list & version equality
struct ModCheckResultPacket : public highlevel::PacketBase
{
	HIGHLEVEL_PACKET_DEFINE_PACKET_TYPE("ModCheckResultPacket");

	uint8 mAccepted = 0;
	uint64 mHostModsHash = 0;
	std::vector<uint8> mReasonBytes;

	virtual void serializeContent(VectorBinarySerializer& serializer, uint8 protocolVersion) override
	{
		serializer.serialize(mAccepted);
		serializer.serialize(mHostModsHash);
		serializer.serializeData(mReasonBytes);
		if (serializer.isReading() && mReasonBytes.size() > netplay_mp::MAX_MOD_REASON_BYTES)
		{
			serializer.setError();
			return;
		}
	}
};
