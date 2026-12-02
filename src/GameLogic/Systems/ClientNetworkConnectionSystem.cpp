#include "EngineCommon/precomp.h"

#include "GameLogic/Systems/ClientNetworkConnectionSystem.h"

#include "GameData/Components/ClientConnectionComponent.generated.h"
#include "GameData/Components/ClientNetworkInterfaceComponent.generated.h"
#include "GameData/GameData.h"
#include "GameData/LogCategories.h"
#include "GameData/WorldLayer.h"

#include "HAL/Network/ConnectionManager.h"

#include "GameUtils/Network/Messages/ClientServer/ConnectMessage.h"
#include "GameUtils/Network/Messages/ServerClient/DisconnectMessage.h"
#include "GameUtils/SharedManagers/WorldHolder.h"

ClientNetworkConnectionSystem::ClientNetworkConnectionSystem(
	WorldHolder& worldHolder,
	const HAL::Network::NetworkAddress& serverAddress,
	const bool& shouldQuitGame
) noexcept
	: mWorldHolder(worldHolder)
	, mServerAddress(serverAddress)
	, mShouldQuitGameRef(shouldQuitGame)
{
}

void ClientNetworkConnectionSystem::update()
{
	SCOPED_PROFILER("ClientNetworkConnectionSystem::update");

	GameData& gameData = mWorldHolder.getGameData();

	auto [networkInterface] = gameData.getGameComponents().getComponents<ClientNetworkInterfaceComponent>();
	ClientConnectionComponent* clientConnection = gameData.getGameComponents().getOrAddComponent<ClientConnectionComponent>();

	if (!networkInterface->getNetwork().isValid())
	{
		return;
	}

	ConnectionId connectionId = clientConnection->getClientConnectionId();
	if (connectionId == InvalidConnectionId || !networkInterface->getNetwork().isServerConnectionOpen(connectionId))
	{
		const auto result = networkInterface->getNetworkRef().connectToServer(mServerAddress);
		if (result.status == HAL::ConnectionManager::ConnectResult::Status::Success)
		{
			connectionId = result.connectionId;
			clientConnection->setClientConnectionId(connectionId);

			LogInfo(LOG_CLIENT_LIFETIME, "Telling the server that we want to connect");
			networkInterface->getNetworkRef().sendMessageToServer(
				connectionId,
				Network::ClientServer::CreateConnectMessage(HAL::ConnectionManager::GetTimestampNow()),
				HAL::ConnectionManager::MessageReliability::Reliable
			);
		}
	}

	if (connectionId == InvalidConnectionId || !networkInterface->getNetwork().isServerConnectionOpen(connectionId))
	{
		return;
	}

	if (mShouldQuitGameRef)
	{
		LogInfo(LOG_CLIENT_LIFETIME, "Telling the server that we want to disconnect");
		networkInterface->getNetworkRef().sendMessageToServer(connectionId, Network::ServerClient::CreateDisconnectMessage(Network::ServerClient::DisconnectReason::ClientShutdown()));
	}
}
