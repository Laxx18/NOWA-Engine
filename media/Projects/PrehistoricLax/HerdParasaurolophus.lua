module("HerdParasaurolophus", package.seeall);
-- Scene: Level42

require("init");

local herdParasaurolophus = nil

-- local physicsActiveComponent = nil;

HerdParasaurolophus = {}

HerdParasaurolophus["connect"] = function(gameObject)
	--herdParasaurolophus = AppStateManager:getGameObjectController():castGameObject(gameObject);
	--physicsActiveComponent = herdParasaurolophus:getPhysicsActiveComponent();
end

HerdParasaurolophus["disconnect"] = function()

end

--HerdParasaurolophus["update"] = function(dt)
	--physicsActiveComponent:applyOmegaForce(Vector3(0, 10, 0));
--end