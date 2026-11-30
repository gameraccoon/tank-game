#include "EngineCommon/precomp.h"

#ifndef DISABLE_SDL
#ifndef SDL_MAIN_USE_CALLBACKS
#define SDL_MAIN_USE_CALLBACKS
#endif
#endif

#include <iostream>
#include <memory>
#include <optional>

#include <raccoon-ecs/error_handling.h>
#ifndef DISABLE_SDL
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_main.h>
#endif // DISABLE_SDL

#include "EngineCommon/Random/Random.h"

#include "GameData/LogCategories.h"

#include "HAL/Network/ConnectionManager.h"

#include "EngineUtils/Application/ArgumentsParser.h"

#ifdef MATCHMAKER_ADDRESS
#include "GameUtils/Matchmaking/MatchmakingClient.h"
#endif

#include "HAL/Base/GameLoop.h"

#include "GameLogic/Application/ConsoleCommands.h"
#include "GameLogic/Game/ApplicationData.h"
#include "GameLogic/Game/GraphicalClient.h"
#include "GameLogic/Game/TankServerGame.h"

#include "AutoTests/AutoTests.h"

namespace
{
	struct WebAppState
	{
#ifndef DISABLE_SDL
		std::unique_ptr<ApplicationData> applicationData;
		std::unique_ptr<GraphicalClient> client;
		TankClientGame* game = nullptr;
		std::function<void()> renderFn;
#else
		std::unique_ptr<ApplicationData> applicationData;
		std::unique_ptr<TankClientGame> game;
#endif // DISABLE_SDL
		HAL::GameLoopRunner gameLoopRunner;
	};

#ifndef DISABLE_SDL
	[[maybe_unused]] SDL_AppResult FailInit(const char* message)
	{
		LogError(LOG_BACKEND, "%s: %s", message, SDL_GetError());
		return SDL_APP_FAILURE;
	}
#endif // DISABLE_SDL
}

#ifndef DISABLE_SDL

SDL_AppResult SDL_AppInit(void** appstate, int argc, char* argv[])
{
	INITIALIZE_STRING_IDS();

	Random::gGlobalGenerator = Random::GlobalGeneratorType(std::random_device()());

	ArgumentsParser arguments(argc, argv);

	if (ConsoleCommands::TryExecuteQuickConsoleCommands(arguments))
	{
		return SDL_APP_SUCCESS;
	}

#ifdef BUILD_AUTO_TESTS
	if (arguments.hasArgument("autotests"))
	{
		return AutoTests::RunTests(arguments) ? SDL_APP_SUCCESS : SDL_APP_FAILURE;
	}
#endif // BUILD_AUTO_TESTS

#ifdef MATCHMAKER_ADDRESS
	const std::string matchmakerAddress = #MATCHMAKER_ADDRESS;
	LogInfo(LOG_BACKEND, "Connecting to the matchmaker address '%s'", matchmakerAddress.c_str());
	const std::optional<std::string> address = MatchmakingClient::ReceiveServerAddressFromMatchmaker(matchmakerAddress);

	if (address.has_value())
	{
		arguments.manuallySetArgument("connect", address.value());
	}
	else
	{
		return SDL_APP_FAILURE;
	}
#endif

	auto state = std::make_unique<WebAppState>();
	state->applicationData = std::make_unique<ApplicationData>(
		0,
		0,
		std::filesystem::current_path(),
		ApplicationData::Render::Enabled
	);

	state->applicationData->renderThread.setAmountOfRenderedGameInstances(1);
	const RenderAccessorGameRef renderAccessor(state->applicationData->renderThread.getAccessor(), 0);

	state->client = std::make_unique<GraphicalClient>(*state->applicationData, 0);
	state->game = &state->client->game;
	state->renderFn = [applicationData = state->applicationData.get(), &engine = state->client->engine]() {
		applicationData->renderThread.runInMainThread(
			applicationData->renderThread.getAccessor(),
			applicationData->resourceManager,
			engine
		);
	};

	state->game->preStart(arguments, renderAccessor);
	state->game->initResources();

	*appstate = state.release();
	return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppEvent(void* appstate, SDL_Event* event)
{
	auto* state = static_cast<WebAppState*>(appstate);
	if (state == nullptr || event == nullptr)
	{
		return SDL_APP_CONTINUE;
	}

	if (state->client != nullptr)
	{
		state->client->engine.processEvent(*event);
	}

	return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppIterate(void* appstate)
{
	auto* state = static_cast<WebAppState*>(appstate);
	if (state == nullptr || state->game == nullptr)
	{
		return SDL_APP_SUCCESS;
	}

	if (state->game->shouldQuitGame())
	{
		return SDL_APP_SUCCESS;
	}

	state->gameLoopRunner.loopBodyFn(
		*state->game,
		[state] {
			state->applicationData->resourceManager.runThreadTasks(Resource::Thread::Loading);
			if (state->renderFn)
			{
				state->renderFn();
			}
		}
	);

	return state->game->shouldQuitGame() ? SDL_APP_SUCCESS : SDL_APP_CONTINUE;
}

void SDL_AppQuit(void* appstate, SDL_AppResult)
{
	std::unique_ptr<WebAppState> state(static_cast<WebAppState*>(appstate));
	if (state == nullptr)
	{
		return;
	}

	if (state->game != nullptr)
	{
		state->game->onGameShutdown();
	}

	if (state->applicationData != nullptr)
	{
		state->applicationData->shutdownThreads();
		state->applicationData->writeProfilingData();
	}
}

#else // DISABLE_SDL

int main(const int argc, char** argv)
{
	INITIALIZE_STRING_IDS();

	Random::gGlobalGenerator = Random::GlobalGeneratorType(std::random_device()());

	ArgumentsParser arguments(argc, argv);

	if (ConsoleCommands::TryExecuteQuickConsoleCommands(arguments))
	{
		return 0;
	}

#ifdef BUILD_AUTO_TESTS
	if (arguments.hasArgument("autotests"))
	{
		return AutoTests::RunTests(arguments) ? 0 : 1;
	}
#endif // BUILD_AUTO_TESTS

#ifdef MATCHMAKER_ADDRESS
	const std::string matchmakerAddress = #MATCHMAKER_ADDRESS;
	LogInfo(LOG_BACKEND, "Connecting to the matchmaker address '%s'", matchmakerAddress.c_str());
	const std::optional<std::string> address = MatchmakingClient::ReceiveServerAddressFromMatchmaker(matchmakerAddress);

	if (address.has_value())
	{
		arguments.manuallySetArgument("connect", address.value());
	}
	else
	{
		return 1;
	}
#endif

	ApplicationData applicationData(
		0,
		0,
		std::filesystem::current_path(),
		ApplicationData::Render::Disabled
	);

	TankClientGame game(nullptr, applicationData.resourceManager, applicationData.threadPool, 0);
	game.preStart(arguments, std::optional<RenderAccessorGameRef>{});
	game.initResources();

	HAL::GameLoopRunner gameLoopRunner;
	while (!game.shouldQuitGame())
	{
		gameLoopRunner.loopBodyFn(game);
	}

	game.onGameShutdown();
	applicationData.shutdownThreads();
	applicationData.writeProfilingData();

	return 0;
}

#endif // DISABLE_SDL
