#include "EngineCommon/precomp.h"

#include "GameLogic/Systems/ClientInpuntSendSystem.h"

#include "GameData/Components/ClientConnectionComponent.generated.h"
#include "GameData/Components/ClientNetworkInterfaceComponent.generated.h"
#include "GameData/GameData.h"
#include "GameData/WorldLayer.h"

#include "HAL/Network/ConnectionManager.h"

#include "GameUtils/Network/GameStateRewinder.h"
#include "GameUtils/Network/Messages/ClientServer/PlayerInputMessage.h"
#include "GameUtils/SharedManagers/WorldHolder.h"

ClientInputSendSystem::ClientInputSendSystem(WorldHolder& worldHolder, GameStateRewinder& gameStateRewinder) noexcept
	: mWorldHolder(worldHolder)
	, mGameStateRewinder(gameStateRewinder)
{
}

void ClientInputSendSystem::update()
{
	SCOPED_PROFILER("ClientInputSendSystem::update");

	if (!mWorldHolder.hasDynamicWorldLayer())
	{
		// don't process the system when we don't have a world we modify yet
		// e.g. before we got the first snapshot of the world from the server
		return;
	}

	GameData& gameData = mWorldHolder.getGameData();

	auto [networkInterface] = gameData.getGameComponents().getComponents<ClientNetworkInterfaceComponent>();

	const ClientConnectionComponent* clientConnection = gameData.getGameComponents().getOrAddComponent<ClientConnectionComponent>();

	if (!networkInterface->getNetwork().isValid())
	{
		return;
	}

	const ConnectionId connectionId = clientConnection->getClientConnectionId();
	if (connectionId == InvalidConnectionId || !networkInterface->getNetwork().isServerConnectionOpen(connectionId))
	{
		return;
	}

	if (!mGameStateRewinder.isInitialClientUpdateIndexSet())
	{
		return;
	}

	networkInterface->getNetworkRef().sendMessageToServer(
		connectionId,
		Network::ClientServer::CreatePlayerInputMessage(mGameStateRewinder),
		HAL::ConnectionManager::MessageReliability::Unreliable
	);
}
