#pragma once

#include "EngineCommon/Types/BasicTypes.h"

enum class NetworkMessageId : u32
{
	Connect = 0,
	ConnectionAccepted = 1,
	Disconnect = 2,
	Ping = 3,
	PlayerInput = 4,
	FrameState = 5,
	WorldSnapshot = 6,
};
