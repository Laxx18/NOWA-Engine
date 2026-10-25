module("Gorilla", package.seeall);
-- Scene: Level3

require("init");

local gorilla = nil

-- local physicsActiveComponent = nil;

Gorilla = {}

Gorilla["connect"] = function(gameObject)
	--gorilla = AppStateManager:getGameObjectController():castGameObject(gameObject);
	--physicsActiveComponent = gorilla:getPhysicsActiveComponent();
end

Gorilla["disconnect"] = function()

end

--Gorilla["update"] = function(dt)
	--physicsActiveComponent:applyOmegaForce(Vector3(0, 10, 0));
--end