#include "EngineCommon/precomp.h"

#include "GameUtils/Network/Messages/ServerClient/ConnectionAcceptedMessage.h"

#include "EngineCommon/TimeConstants.h"
#include "EngineCommon/Types/Serialization.h"

#include "GameData/Components/CharacterStateComponent.generated.h"
#include "GameData/LogCategories.h"
#include "GameData/Network/NetworkMessageIds.h"

#include "GameUtils/Network/GameStateRewinder.h"

namespace Network::ServerClient
{
	HAL::Network::Message CreateConnectionAcceptedMessage(const u32 updateIdx, const u64 forwardedTimestamp)
	{
		std::vector<std::byte> connectMessageData;

		Serialization::AppendNumber<u32>(connectMessageData, updateIdx);
		Serialization::AppendNumber<u64>(connectMessageData, forwardedTimestamp);

		LogInfo(LOG_NETWORK_MESSAGES, "Server sent connection accepted message on update %u", updateIdx);

		return HAL::Network::Message{
			static_cast<u32>(NetworkMessageId::ConnectionAccepted),
			connectMessageData
		};
	}

	void ApplyConnectionAcceptedMessage(GameStateRewinder& gameStateRewinder, const u64 timestampNow, const std::span<const std::byte> messagePayload)
	{
		size_t streamIndex = 0;
		const u32 serverUpdateIdx = Serialization::ReadNumber<u32>(messagePayload, streamIndex).value_or(0);
		const u64 sentTimestamp = Serialization::ReadNumber<u64>(messagePayload, streamIndex).value_or(0);
		// time in microseconds
		const u64 roundTripTimeUs = timestampNow - sentTimestamp;
		const u64 oneWayTimeUs = roundTripTimeUs / 2;
		const u32 previousClientUpdateIdx = gameStateRewinder.getTimeData().lastFixedUpdateIndex;

		// estimate the frame we should be simulating on the client
		const u32 estimatedClientUpdateIndex = serverUpdateIdx + static_cast<u32>(std::ceil(static_cast<float>(oneWayTimeUs) / static_cast<float>(std::chrono::microseconds(TimeConstants::ONE_FIXED_UPDATE_DURATION).count())));

		LogInfo(LOG_NETWORK_MESSAGES, "Received connection accepted message on client frame %u with RTT: %llums. Server update index: %u Estimated client update index: %u", previousClientUpdateIdx, roundTripTimeUs / 1000ull, serverUpdateIdx, estimatedClientUpdateIndex);

		gameStateRewinder.setInitialClientUpdateIndexes(serverUpdateIdx, estimatedClientUpdateIndex);
	}
} // namespace Network::ServerClient
