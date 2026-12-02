#pragma once

#include <raccoon-ecs/utils/system.h>

class WorldHolder;
class GameStateRewinder;

/**
 * System that sends commands and moves generated during the frame
 */
class ServerFrameStateSendSystem final : public RaccoonEcs::System
{
public:
	ServerFrameStateSendSystem(WorldHolder& worldHolder, GameStateRewinder& gameStateRewinder) noexcept;

	void update() override;

private:
	WorldHolder& mWorldHolder;
	GameStateRewinder& mGameStateRewinder;
};
