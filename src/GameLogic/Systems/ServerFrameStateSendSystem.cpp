#include "EngineCommon/precomp.h"

#include "GameLogic/Systems/ServerFrameStateSendSystem.h"

#include "GameData/Components/NetworkIdComponent.generated.h"
#include "GameData/Components/ServerConnectionsComponent.generated.h"
#include "GameData/Components/ServerNetworkInterfaceComponent.generated.h"
#include "GameData/Components/TimeComponent.generated.h"
#include "GameData/Components/TransformComponent.generated.h"
#include "GameData/GameData.h"
#include "GameData/WorldLayer.h"

#include "GameUtils/Network/GameStateRewinder.h"
#include "GameUtils/Network/Messages/ServerClient/FrameStateMessage.h"
#include "GameUtils/SharedManagers/WorldHolder.h"

ServerFrameStateSendSystem::ServerFrameStateSendSystem(WorldHolder& worldHolder, GameStateRewinder& gameStateRewinder) noexcept
	: mWorldHolder(worldHolder)
	, mGameStateRewinder(gameStateRewinder)
{
}

void ServerFrameStateSendSystem::update()
{
	SCOPED_PROFILER("ServerCommandsSendSystem::update");
	WorldLayer& world = mWorldHolder.getDynamicWorldLayer();
	GameData& gameData = mWorldHolder.getGameData();

	auto [networkInterface] = gameData.getGameComponents().getComponents<ServerNetworkInterfaceComponent>();

	if (!networkInterface->getNetwork().isValid())
	{
		return;
	}

	const ServerConnectionsComponent* serverConnections = mGameStateRewinder.getNotRewindableComponents().getOrAddComponent<const ServerConnectionsComponent>();

	const auto& connections = serverConnections->getClientData();

	if (connections.empty())
	{
		return;
	}

	const auto [time] = world.getWorldComponents().getComponents<const TimeComponent>();
	AssertFatal(time, "TimeComponent should be created before the game run");
	const TimeData& timeValue = *time->getValue();
	const u32 firstFrameUpdateIdx = timeValue.lastFixedUpdateIndex - timeValue.countFixedTimeUpdatesThisFrame + 1;

	TupleVector<const TransformComponent*, const NetworkIdComponent*> components;
	world.getEntityManager().getComponents<const TransformComponent, const NetworkIdComponent>(components);

	for (int i = 0; i < timeValue.countFixedTimeUpdatesThisFrame; ++i)
	{
		const u32 updateIdx = firstFrameUpdateIdx + i;

		const Network::GameplayCommandHistoryRecord& updateCommands = mGameStateRewinder.getCommandsForUpdate(updateIdx);
		for (const auto [connectionId, oneClientData] : connections)
		{
			const std::optional<u32> lastPlayerInputUpdateIdxOption = mGameStateRewinder.getLastKnownInputUpdateIdxForPlayer(connectionId);
			const u32 lastPlayerInputUpdateIdx = lastPlayerInputUpdateIdxOption.value_or(0);

			networkInterface->getNetworkRef().sendMessageToClient(
				connectionId,
				Network::ServerClient::CreateFrameStateMessage(world, components, updateCommands, connectionId, updateIdx, lastPlayerInputUpdateIdx, oneClientData.indexShift),
				HAL::ConnectionManager::MessageReliability::Reliable
			);
		}
	}
}
