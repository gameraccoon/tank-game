#include "EngineCommon/precomp.h"

#include "EngineCommon/TimeConstants.h"

#ifndef DEDICATED_SERVER

#include "EngineCommon/Types/String/ResourcePath.h"

#include "GameData/ComponentRegistration/ComponentFactoryRegistration.h"
#include "GameData/ComponentRegistration/ComponentJsonSerializerRegistration.h"
#include "GameData/Components/ClientConnectionComponent.generated.h"
#include "GameData/Components/ClientNetworkInterfaceComponent.generated.h"
#include "GameData/Components/GameplayCommandFactoryComponent.generated.h"
#include "GameData/Components/MoveInterpolationComponent.generated.h"
#include "GameData/Components/NetworkIdComponent.generated.h"
#include "GameData/Components/ReceivedNetworkMessagesComponent.generated.h"
#include "GameData/Components/RenderAccessorComponent.generated.h"
#include "GameData/Components/StateMachineComponent.generated.h"
#include "GameData/Components/TimeComponent.generated.h"
#include "GameData/LogCategories.h"
#include "GameData/Network/EntityMoveData.h"

#include "HAL/Base/Engine.h"

#include "EngineUtils/Application/ArgumentsParser.h"
#include "EngineUtils/ResourceManagement/ResourceManager.h"

#include "GameUtils/Network/GameplayCommands/GameplayCommandFactoryRegistration.h"
#include "GameUtils/Network/GameStateRewinder.h"
#include "GameUtils/World/GameDataLoader.h"

#include "GameLogic/Game/TankClientGame.h"
#include "GameLogic/Systems/AnimationSystem.h"
#include "GameLogic/Systems/ApplyConfirmedMovesSystem.h"
#include "GameLogic/Systems/ApplyGameplayCommandsSystem.h"
#include "GameLogic/Systems/ApplyInputToEntitySystem.h"
#include "GameLogic/Systems/CharacterStateSystem.h"
#include "GameLogic/Systems/ClientInpuntSendSystem.h"
#include "GameLogic/Systems/ClientNetworkConnectionSystem.h"
#include "GameLogic/Systems/ClientNetworkMessageSystem.h"
#include "GameLogic/Systems/CollisionResolutionSystem.h"
#include "GameLogic/Systems/ControlSystem.h"
#include "GameLogic/Systems/DeadEntitiesDestructionSystem.h"
#include "GameLogic/Systems/DebugDrawSystem.h"
#include "GameLogic/Systems/DebugInputSystem.h"
#include "GameLogic/Systems/FetchClientInputFromHistorySystem.h"
#include "GameLogic/Systems/FetchConfirmedCommandsSystem.h"
#include "GameLogic/Systems/InputSystem.h"
#include "GameLogic/Systems/MovementSystem.h"
#include "GameLogic/Systems/PopulateInputHistorySystem.h"
#include "GameLogic/Systems/ProjectileLifetimeSystem.h"
#include "GameLogic/Systems/RenderSystem.h"
#include "GameLogic/Systems/ResourceStreamingSystem.h"
#include "GameLogic/Systems/SaveMovementForInterpolationSystem.h"
#include "GameLogic/Systems/ShootingSystem.h"

#ifdef IMGUI_ENABLED
#include "GameLogic/Systems/ImguiSystem.h"
#endif // IMGUI_ENABLED
#include "GameLogic/Initialization/StateMachines.h"

void TankClientGame::preStart(const ArgumentsParser& arguments, std::optional<RenderAccessorGameRef> renderAccessor)
{
	SCOPED_PROFILER("TankClientGame::preStart");

	ComponentsRegistration::RegisterComponents(getComponentFactory());
	ComponentsRegistration::RegisterJsonSerializers(getComponentSerializers());

	initSystems();

	initializeGame(arguments, renderAccessor);

	mGameStateRewinder.setWorldInitializeFn([](GameStateRewinder& gameStateRewinder, WorldLayer& dynamicWorld) {
		TimeComponent* timeComponent = dynamicWorld.getWorldComponents().addComponent<TimeComponent>();
		timeComponent->setValue(&gameStateRewinder.getTimeData());
	});

	Game::preStart(arguments);

#ifndef DISABLE_SDL
	if (HAL::Engine* engine = getEngine())
	{
		engine->init(this, &getInputData());
	}
#endif // !DISABLE_SDL
}

void TankClientGame::initResources()
{
	SCOPED_PROFILER("TankGameClient::initResources");
	getResourceManager().loadAtlasesData(RelativeResourcePath("resources/atlas/atlas-list.json"));
	Game::initResources();
}

void TankClientGame::dynamicTimePreFrameUpdate(const float dt, const int plannedFixedTimeUpdates)
{
	SCOPED_PROFILER("TankClientGame::dynamicTimePreFrameUpdate");
	LogInfo(LOG_LOCAL_DEBUGGING, "dynamicTimePreFrameUpdate %d", plannedFixedTimeUpdates);

	consumeNetworkMessages();

	Game::dynamicTimePreFrameUpdate(dt, plannedFixedTimeUpdates);

	getConnectionManager().processNetworkEvents();

	processCorrections();
}

void TankClientGame::fixedTimeUpdate(const float dt)
{
	SCOPED_PROFILER("TankClientGame::fixedTimeUpdate");

	// don't process gameplay updates while we're waiting for the world snapshot from the server
	if (mGameStateRewinder.getLastAuthoritativeClientUpdateIdx() <= 0)
	{
		LogInfo(LOG_LOCAL_DEBUGGING, "Skip fixedTimeUpdate before we connect");
		return;
	}

	LogInfo(LOG_LOCAL_DEBUGGING, "fixedTimeUpdate");

	mGameStateRewinder.advancePredictedUpdateToNextUpdate(mGameStateRewinder.getLastPredictedClientUpdateIdx().value_or(mGameStateRewinder.getLastAuthoritativeClientUpdateIdx()) + 1);

	const auto [time] = getWorldHolder().getDynamicWorldLayer().getWorldComponents().getComponents<const TimeComponent>();
	const u32 thisUpdateIdx = time->getValue()->lastFixedUpdateIndex + 1;
	mGameStateRewinder.advancePredictedUpdateToNextUpdate(thisUpdateIdx);
	getWorldHolder().setDynamicWorld(mGameStateRewinder.getLastPredictedDynamicWorld());

	Game::fixedTimeUpdate(dt);

	mFrameTimeCorrector.advanceOneUpdate();
}

void TankClientGame::dynamicTimePostFrameUpdate(const float dt, const int processedFixedTimeUpdates)
{
	SCOPED_PROFILER("TankClientGame::dynamicTimePostFrameUpdate");
	LogInfo(LOG_LOCAL_DEBUGGING, "dynamicTimePostFrameUpdate %d", processedFixedTimeUpdates);

	Game::dynamicTimePostFrameUpdate(dt, processedFixedTimeUpdates);
	if (mShouldQuitGameNextTick)
	{
		mShouldQuitGame = true;
	}

	auto [clientConnection] = getWorldHolder().getGameData().getGameComponents().getComponents<ClientConnectionComponent>();
	if (clientConnection != nullptr)
	{
		const ConnectionId connectionId = clientConnection->getClientConnectionId();
		getConnectionManager().flushMessagesForServerConnection(connectionId);
	}
}

std::chrono::duration<int64_t, std::micro> TankClientGame::getFrameLengthCorrection() const
{
	return mFrameTimeCorrector.getFrameLengthCorrection();
}

TimeData& TankClientGame::getTimeData()
{
	return mGameStateRewinder.getTimeData();
}

void TankClientGame::initSystems()
{
	SCOPED_PROFILER("TankClientGame::initSystems");

#ifndef DISABLE_SDL
	getNotPausablePreFrameSystemsManager().registerSystem<DebugInputSystem>(getWorldHolder(), getInputData(), mShouldPauseGame);
#endif // !DISABLE_SDL

#ifndef DISABLE_SDL
	getPreFrameSystemsManager().registerSystem<InputSystem>(getWorldHolder(), getInputData());
#endif // !DISABLE_SDL
	getPreFrameSystemsManager().registerSystem<PopulateInputHistorySystem>(getWorldHolder(), mGameStateRewinder);
	getPreFrameSystemsManager().registerSystem<ClientInputSendSystem>(getWorldHolder(), mGameStateRewinder);
	getPreFrameSystemsManager().registerSystem<ClientNetworkConnectionSystem>(getWorldHolder(), mServerAddress, mShouldQuitGameNextTick);
	getPreFrameSystemsManager().registerSystem<ClientNetworkMessageSystem>(getWorldHolder(), mGameStateRewinder, mFrameTimeCorrector, mShouldQuitGameNextTick);

	getGameLogicSystemsManager().registerSystem<FetchConfirmedCommandsSystem>(getWorldHolder(), mGameStateRewinder);
	getGameLogicSystemsManager().registerSystem<FetchClientInputFromHistorySystem>(getWorldHolder(), mGameStateRewinder);
	getGameLogicSystemsManager().registerSystem<SaveMovementForInterpolationSystem>(getWorldHolder());
	getGameLogicSystemsManager().registerSystem<ApplyConfirmedMovesSystem>(getWorldHolder(), mGameStateRewinder);
	getGameLogicSystemsManager().registerSystem<ApplyGameplayCommandsSystem>(getWorldHolder(), mGameStateRewinder);
	getGameLogicSystemsManager().registerSystem<ApplyInputToEntitySystem>(getWorldHolder());
	getGameLogicSystemsManager().registerSystem<ControlSystem>(getWorldHolder());
	getGameLogicSystemsManager().registerSystem<ProjectileLifetimeSystem>(getWorldHolder());
	getGameLogicSystemsManager().registerSystem<DeadEntitiesDestructionSystem>(getWorldHolder());
	getGameLogicSystemsManager().registerSystem<CharacterStateSystem>(getWorldHolder());
	getGameLogicSystemsManager().registerSystem<MovementSystem>(getWorldHolder());
	getGameLogicSystemsManager().registerSystem<CollisionResolutionSystem>(getWorldHolder());
	getGameLogicSystemsManager().registerSystem<ShootingSystem>(getWorldHolder());
	getGameLogicSystemsManager().registerSystem<AnimationSystem>(getWorldHolder());

	getNotPausableRenderSystemsManager().registerSystem<ResourceStreamingSystem>(getWorldHolder(), getResourceManager());

#ifndef DISABLE_SDL
	getNotPausableRenderSystemsManager().registerSystem<RenderSystem>(getWorldHolder(), getResourceManager());
	getNotPausableRenderSystemsManager().registerSystem<DebugDrawSystem>(getWorldHolder(), mGameStateRewinder, getResourceManager());

#if defined(IMGUI_ENABLED)
	if (HAL::Engine* engine = getEngine())
	{
		getNotPausableRenderSystemsManager().registerSystem<ImguiSystem>(mImguiDebugData, *engine);
	}
#endif // IMGUI_ENABLED
#endif // !DISABLE_SDL
}

void TankClientGame::consumeNetworkMessages()
{
	SCOPED_PROFILER("TankClientGame::consumeNetworkMessages");

	auto [clientConnection] = getWorldHolder().getGameData().getGameComponents().getComponents<ClientConnectionComponent>();
	if (clientConnection == nullptr)
	{
		return;
	}

	const ConnectionId connectionId = clientConnection->getClientConnectionId();

	auto [networkMessages] = getWorldHolder().getGameData().getGameComponents().getComponents<ReceivedNetworkMessagesComponent>();
	networkMessages->getMessagesRef() = getConnectionManager().consumeReceivedClientMessages(connectionId);
}

void TankClientGame::processCorrections()
{
	SCOPED_PROFILER("TankGameClient::processCorrections");

	if (mGameStateRewinder.getFirstAuthoritativeClientUpdateIdx() == mGameStateRewinder.getLastAuthoritativeClientUpdateIdx())
	{
		// we didn't get any new authoritative updates, no need to rewind
		return;
	}

	correctUpdates(mGameStateRewinder.getLastAuthoritativeClientUpdateIdx() + 1);

	removeOldUpdates();

	LogInfo(
		LOG_LOCAL_DEBUGGING,
		"first authoritative %d == last authoritative %d < last predicted %d",
		mGameStateRewinder.getFirstAuthoritativeClientUpdateIdx(),
		mGameStateRewinder.getLastAuthoritativeClientUpdateIdx(),
		mGameStateRewinder.getLastPredictedClientUpdateIdx()
	);
}

void TankClientGame::correctUpdates(const u32 firstUpdateToResimulateIdx)
{
	SCOPED_PROFILER("TankClientGame::correctUpdates");

	if (firstUpdateToResimulateIdx > mGameStateRewinder.getLastPredictedClientUpdateIdx())
	{
		mGameStateRewinder.resetPredictedGameState();
		getWorldHolder().setDynamicWorld(mGameStateRewinder.getLastPredictedDynamicWorld());
		LogInfo(LOG_LOCAL_DEBUGGING, "Can't resimulate in the future");
		return;
	}

	WorldLayer& world = getWorldHolder().getDynamicWorldLayer();

	// don't store references to component data, since the components will be destroyed during history rewinding
	const TimeData lastUpdateTime = *std::get<0>(world.getWorldComponents().getComponents<const TimeComponent>())->getValue();

	if (firstUpdateToResimulateIdx > lastUpdateTime.lastFixedUpdateIndex)
	{
		mGameStateRewinder.resetPredictedGameState();
		getWorldHolder().setDynamicWorld(mGameStateRewinder.getLastPredictedDynamicWorld());
		LogInfo(LOG_LOCAL_DEBUGGING, "Nothing to resimulate");
		return;
	}

	const float fixedUpdateDt = lastUpdateTime.lastFixedUpdateDt;

	// save moves from the abandoned history version
	std::vector<EntityMoveData> copyOfOldMoves = mGameStateRewinder.getMovesForUpdate(lastUpdateTime.lastFixedUpdateIndex);

	LogInfo(LOG_STATE_REWINDING, "Correct client updates from %u to %u", firstUpdateToResimulateIdx, lastUpdateTime.lastFixedUpdateIndex);

	AssertFatal(firstUpdateToResimulateIdx <= lastUpdateTime.lastFixedUpdateIndex, "We can't correct updates from the future");
	const u32 lastUpdateToResimulateIdx = lastUpdateTime.lastFixedUpdateIndex;

	mGameStateRewinder.resetPredictedGameState();
	getWorldHolder().setDynamicWorld(mGameStateRewinder.getLastPredictedDynamicWorld());

	// resimulate the predicted frames
	for (u32 updateIdx = firstUpdateToResimulateIdx; updateIdx <= lastUpdateToResimulateIdx; ++updateIdx)
	{
		fixedTimeUpdate(fixedUpdateDt);
	}

	// set the moves from the old history version for interpolation
	{
		SCOPED_PROFILER("UpdateInterpolationData");
		constexpr int INTERPOLATION_UPDATES = static_cast<int>(0.2f / TimeConstants::ONE_FIXED_UPDATE_SEC);
		constexpr float NO_INTERPOLATION_DISTANCE = 1.5f;
		constexpr float NO_INTERPOLATION_DISTANCE_SQ = NO_INTERPOLATION_DISTANCE * NO_INTERPOLATION_DISTANCE;
		getWorldHolder().getDynamicWorldLayer().getEntityManager().forEachComponentSet<MoveInterpolationComponent, const NetworkIdComponent>([&copyOfOldMoves, lastUpdateTime](MoveInterpolationComponent* moveInterpolation, const NetworkIdComponent* networkId) {
			const NetworkEntityId id = networkId->getId();
			// this is quite expensive, but we assume we are not doing this often, and there are not many moving entities
			const auto it = std::ranges::find_if(copyOfOldMoves, [id](const EntityMoveData& moveData) {
				return moveData.networkEntityId == id;
			});

			if (it != copyOfOldMoves.end() && (it->location - moveInterpolation->getOriginalPosition()).qSize() > NO_INTERPOLATION_DISTANCE_SQ)
			{
				moveInterpolation->setOriginalPosition(it->location);
				moveInterpolation->setOriginalTimestamp(lastUpdateTime.lastFixedUpdateTimestamp);
				moveInterpolation->setTargetTimestamp(lastUpdateTime.lastFixedUpdateTimestamp.getIncreasedByUpdateCount(INTERPOLATION_UPDATES));
			}
		});
	}
}

void TankClientGame::removeOldUpdates()
{
	SCOPED_PROFILER("TankGameClient::removeOldUpdates");

	mGameStateRewinder.trimOldUpdates(mGameStateRewinder.getLastAuthoritativeClientUpdateIdx());
}

void TankClientGame::initializeGame(const ArgumentsParser& arguments, std::optional<RenderAccessorGameRef> renderAccessor)
{
	const std::optional<HAL::Network::NetworkAddress> newNetworkAddress = HAL::Network::NetworkAddress::FromString(arguments.getArgumentValue("connect").value_or("127.0.0.1:14436"));
	if (newNetworkAddress.has_value())
	{
		mServerAddress = *newNetworkAddress;
	}

	GameDataLoader::LoadWorld(getWorldHolder().getStaticWorldLayer(), std::filesystem::current_path(), arguments.getArgumentValue("world").value_or("test"), getComponentSerializers());
	GameDataLoader::LoadGameData(getGameData(), std::filesystem::current_path(), arguments.getArgumentValue("gameData").value_or("gameData"), getComponentSerializers());

	{
		RenderAccessorComponent* renderAccessorComponent = getGameData().getGameComponents().addComponent<RenderAccessorComponent>();
		renderAccessorComponent->setAccessor(renderAccessor);
	}
	{
		ClientNetworkInterfaceComponent* networkInterface = getWorldHolder().getGameData().getGameComponents().addComponent<ClientNetworkInterfaceComponent>();
		networkInterface->setNetwork(HAL::ClientNonRecordableNetworkInterface(getConnectionManager()));
	}
	getWorldHolder().getGameData().getGameComponents().addComponent<ReceivedNetworkMessagesComponent>();

	{
		GameplayCommandFactoryComponent* gameplayFactory = mGameStateRewinder.getNotRewindableComponents().addComponent<GameplayCommandFactoryComponent>();
		RegisterGameplayCommands(gameplayFactory->getInstanceRef());
	}

	{
		auto* sm = getGameData().getGameComponents().getOrAddComponent<StateMachineComponent>();
		StateMachines::RegisterStateMachines(sm);
	}
}

#endif // !DEDICATED_SERVER
