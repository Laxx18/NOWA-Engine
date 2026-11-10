module("Velociraptor", package.seeall);
-- Scene: NavTest

require("init");

local velociraptor = nil

-- local physicsActiveComponent = nil;

Velociraptor = {}

Velociraptor["connect"] = function(gameObject)
	--velociraptor = AppStateManager:getGameObjectController():castGameObject(gameObject);
	--physicsActiveComponent = velociraptor:getPhysicsActiveComponent();
end

Velociraptor["disconnect"] = function()

end

--Velociraptor["update"] = function(dt)
	--physicsActiveComponent:applyOmegaForce(Vector3(0, 10, 0));
--end