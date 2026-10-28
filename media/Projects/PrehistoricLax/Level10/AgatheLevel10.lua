module("AgatheLevel10", package.seeall);
-- Scene: Level10

require("init");

local prehistoricAgathe_0 = nil

-- local physicsActiveComponent = nil;

AgatheLevel10 = {}

AgatheLevel10["connect"] = function(gameObject)
	--prehistoricAgathe_0 = AppStateManager:getGameObjectController():castGameObject(gameObject);
	--physicsActiveComponent = prehistoricAgathe_0:getPhysicsActiveComponent();
end

AgatheLevel10["disconnect"] = function()

end

--AgatheLevel10["update"] = function(dt)
	--physicsActiveComponent:applyOmegaForce(Vector3(0, 10, 0));
--end