#include "EngineCommon/precomp.h"

#include "GameUtils/Network/Messages/ServerClient/FrameStateMessage.h"

#include "EngineCommon/Types/Serialization.h"

#include "EngineData/Geometry/Vector2D.h"

#include "GameData/Components/GameplayCommandFactoryComponent.generated.h"
#include "GameData/Components/NetworkIdComponent.generated.h"
#include "GameData/Components/TransformComponent.generated.h"
#include "GameData/LogCategories.h"
#include "GameData/Network/EntityMoveData.h"
#include "GameData/Network/NetworkMessageIds.h"

#include "GameUtils/Network/FrameTimeCorrector.h"
#include "GameUtils/Network/GameStateRewinder.h"

namespace Network::ServerClient
{
	template<typename T, typename... Values>
	static T packBoolsIntoBitset(Values... values)
	{
		static_assert(sizeof...(Values) <= sizeof(T) * 8, "Too many values to pack into bitset");
		T result = 0;
		size_t bitIndex = 0;
		((result |= (values << bitIndex++)), ...);
		return result;
	}

	template<typename T, size_t bitIndex>
	static bool isBitSet(T bitset)
	{
		static_assert(bitIndex < sizeof(T) * 8, "Bit index is out of range");
		return (bitset & (1 << bitIndex)) != 0;
	}

	HAL::Network::Message CreateFrameStateMessage(WorldLayer& world, const TupleVector<const TransformComponent*, const NetworkIdComponent*>& components, const GameplayCommandHistoryRecord& commandList, const ConnectionId connectionId, const u32 updateIdx, const u32 lastKnownPlayerInputUpdateIdx, const s32 indexShift)
	{
		std::vector<std::byte> messageData;

		const bool hasMissingInput = lastKnownPlayerInputUpdateIdx < updateIdx;
		const bool hasIndexShift = indexShift != 0;

		Serialization::AppendNumber<u8>(messageData, packBoolsIntoBitset<u8>(hasMissingInput, hasIndexShift));
		if (hasMissingInput)
		{
			Serialization::AppendNumber<u32>(messageData, lastKnownPlayerInputUpdateIdx);
		}

		if (hasIndexShift)
		{
			Serialization::AppendNumber<s32>(messageData, indexShift);
		}

		Serialization::AppendNumber<u32>(messageData, updateIdx);

		const size_t totalCommandsCount = commandList.gameplayGeneratedCommands.list.size() + commandList.externalCommands.list.size();
		AssertFatal(totalCommandsCount < static_cast<size_t>(std::numeric_limits<u16>::max()), "We have more messages than our size type can store");
		Serialization::AppendNumberNarrowCast<u16>(messageData, totalCommandsCount);
		for (const GameplayCommand::Ptr& gameplayCommand : commandList.externalCommands.list)
		{
			Serialization::AppendNumber<u16>(messageData, static_cast<u16>(gameplayCommand->getType()));
			gameplayCommand->serverSerialize(world, messageData, connectionId);
		}
		for (const GameplayCommand::Ptr& gameplayCommand : commandList.gameplayGeneratedCommands.list)
		{
			Serialization::AppendNumber<u16>(messageData, static_cast<u16>(gameplayCommand->getType()));
			gameplayCommand->serverSerialize(world, messageData, connectionId);
		}

		for (auto [transform, networkId] : components)
		{
			Serialization::AppendNumber<u64>(messageData, networkId->getId());
			const Vector2D location = transform->getLocation();
			const Vector2D direction = transform->getDirection();
			Serialization::AppendNumber<f32>(messageData, location.x);
			Serialization::AppendNumber<f32>(messageData, location.y);
			Serialization::AppendNumber<f32>(messageData, direction.x);
			Serialization::AppendNumber<f32>(messageData, direction.y);
		}

		return HAL::Network::Message{
			static_cast<u32>(NetworkMessageId::FrameState),
			std::move(messageData)
		};
	}

	void ApplyFrameStateMessage(GameStateRewinder& stateRewinder, FrameTimeCorrector& frameTimeCorrector, const std::span<const std::byte> messagePayload)
	{
		size_t streamIndex = 0;
		u32 lastReceivedInputUpdateIdx = 0;
		const u8 bitset = Serialization::ReadNumber<u8>(messagePayload, streamIndex).value_or(0);
		const bool hasMissingInput = isBitSet<u8, 0>(bitset);
		const bool hasIndexShift = isBitSet<u8, 1>(bitset);

		if (hasMissingInput)
		{
			lastReceivedInputUpdateIdx = Serialization::ReadNumber<u32>(messagePayload, streamIndex).value_or(0);
		}

		s32 indexShift = 0;
		if (hasIndexShift)
		{
			indexShift = Serialization::ReadNumber<s32>(messagePayload, streamIndex).value_or(0);
			LogInfo(LOG_STATE_REWINDING, "Index shift requested: %d", indexShift);
		}
		frameTimeCorrector.updateIndexShift(indexShift);

		const auto [gameplayCommandFactory] = stateRewinder.getNotRewindableComponents().getComponents<const GameplayCommandFactoryComponent>();

		const u32 clientUpdateIdx = Serialization::ReadNumber<u32>(messagePayload, streamIndex).value_or(0);

		// we are not interested in values greater than the update idx of input that we are processing
		// for any non-relevant value, assume it is equal to updateIdx
		lastReceivedInputUpdateIdx = hasMissingInput ? std::min(lastReceivedInputUpdateIdx, clientUpdateIdx) : clientUpdateIdx;

		AssertFatal(lastReceivedInputUpdateIdx <= clientUpdateIdx, "We can't have input update from the future");

		const size_t itemsCount = static_cast<size_t>(Serialization::ReadNumber<u16>(messagePayload, streamIndex).value_or(0));

		std::vector<GameplayCommand::Ptr> commands;
		commands.reserve(itemsCount);
		for (size_t i = 0; i < itemsCount; ++i)
		{
			if (auto command = gameplayCommandFactory->getInstance().deserialize(messagePayload, streamIndex))
			{
				commands.push_back(std::move(command));
			}
			LogInfo(LOG_COMMANDS, "Command %u added on client on update %u for update %u", commands.back()->getType(), stateRewinder.getTimeData().lastFixedUpdateIndex + 1, clientUpdateIdx);
		}

		std::vector<EntityMoveData> moves;
		moves.reserve((messagePayload.size() - streamIndex) / (8 + 4 + 4 + 4));
		const size_t dataSize = messagePayload.size();
		while (streamIndex < dataSize)
		{
			const u64 networkEntityId = Serialization::ReadNumber<u64>(messagePayload, streamIndex).value_or(0);
			Vector2D location{};
			location.x = Serialization::ReadNumber<f32>(messagePayload, streamIndex).value_or(0);
			location.y = Serialization::ReadNumber<f32>(messagePayload, streamIndex).value_or(0);
			Vector2D direction{};
			direction.x = Serialization::ReadNumber<f32>(messagePayload, streamIndex).value_or(0);
			direction.y = Serialization::ReadNumber<f32>(messagePayload, streamIndex).value_or(0);

			moves.emplace_back(networkEntityId, location, direction);
		}

		stateRewinder.applyAuthoritativeUpdateState(clientUpdateIdx, std::move(moves), std::move(commands));
	}
} // namespace Network::ServerClient
