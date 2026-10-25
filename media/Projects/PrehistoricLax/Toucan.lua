module("Toucan", package.seeall);
-- Scene: Level6

require("init");

local toucan = nil

-- local physicsActiveComponent = nil;

Toucan = {}

Toucan["connect"] = function(gameObject)
	--toucan = AppStateManager:getGameObjectController():castGameObject(gameObject);
	--physicsActiveComponent = toucan:getPhysicsActiveComponent();
end

Toucan["disconnect"] = function()

end

--Toucan["update"] = function(dt)
	--physicsActiveComponent:applyOmegaForce(Vector3(0, 10, 0));
--end