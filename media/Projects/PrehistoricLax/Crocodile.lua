module("Crocodile", package.seeall);
-- Scene: Level6

require("init");

local crocodile = nil

-- local physicsActiveComponent = nil;

Crocodile = {}

Crocodile["connect"] = function(gameObject)
	--crocodile = AppStateManager:getGameObjectController():castGameObject(gameObject);
	--physicsActiveComponent = crocodile:getPhysicsActiveComponent();
end

Crocodile["disconnect"] = function()

end

--Crocodile["update"] = function(dt)
	--physicsActiveComponent:applyOmegaForce(Vector3(0, 10, 0));
--end