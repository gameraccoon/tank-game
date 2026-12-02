#include "EngineCommon/precomp.h"

#include <memory>

#include <gtest/gtest.h>

#include "GameData/ComponentRegistration/ComponentFactoryRegistration.h"
#include "GameData/GameData.h"
#include "GameData/WorldLayer.h"

#include "GameUtils/Network/GameStateRewinder.h"
#include "GameUtils/Network/Messages/ServerClient/ConnectionAcceptedMessage.h"

namespace TestConnectionAcceptedMessageInternal
{
	struct TestClientGame
	{
		ComponentFactory componentFactory;
		WorldLayer world{ componentFactory };
		GameData gameData{ componentFactory };
		GameStateRewinder stateRewinder{ GameStateRewinder::HistoryType::Client, componentFactory };
	};

	static std::unique_ptr<TestClientGame> CreateClientGameInstance()
	{
		std::unique_ptr<TestClientGame> testGame = std::make_unique<TestClientGame>();
		ComponentsRegistration::RegisterComponents(testGame->componentFactory);
		return testGame;
	}
} // namespace TestConnectionAcceptedMessageInternal

TEST(ConnectionAcceptedMessage, HistoryWithSingleRecord_ConnectionAcceptedMessageReceived_SetsCorrectClientIndex)
{
	using namespace TestConnectionAcceptedMessageInternal;

	HAL::Network::Message message = Network::ServerClient::CreateConnectionAcceptedMessage(400u, 50000000u);

	auto clientGame = CreateClientGameInstance();

	EXPECT_FALSE(clientGame->stateRewinder.isInitialClientUpdateIndexSet());
	Network::ServerClient::ApplyConnectionAcceptedMessage(clientGame->stateRewinder, 50320000u, message.getPayloadRef());

	EXPECT_TRUE(clientGame->stateRewinder.isInitialClientUpdateIndexSet());
	EXPECT_EQ(clientGame->stateRewinder.getTimeData().lastFixedUpdateIndex, 398u);
}

TEST(ConnectionAcceptedMessage, HistoryWithEnoughOldRecords_ConnectionAcceptedMessageReceived_SetsCorrectClientIndex)
{
	using namespace TestConnectionAcceptedMessageInternal;

	const HAL::Network::Message message = Network::ServerClient::CreateConnectionAcceptedMessage(400u, 50000000u);

	const auto clientGame = CreateClientGameInstance();
	for (u32 i = 0; i < 19; ++i)
	{
		clientGame->stateRewinder.advanceAuthoritativeUpdateToNextUpdate(i + 1);
		clientGame->stateRewinder.getTimeData().fixedUpdate(0.033f, 1);
	}

	EXPECT_FALSE(clientGame->stateRewinder.isInitialClientUpdateIndexSet());
	Network::ServerClient::ApplyConnectionAcceptedMessage(clientGame->stateRewinder, 50640000u, message.getPayloadRef());

	EXPECT_TRUE(clientGame->stateRewinder.isInitialClientUpdateIndexSet());
	EXPECT_EQ(clientGame->stateRewinder.getTimeData().lastFixedUpdateIndex, 410u);
}
