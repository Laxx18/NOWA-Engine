module("KeyArtCamera", package.seeall);

-- Scene: KeyArt
-- On play the view switches from the editor camera (MainCamera) to the GameCamera, which is placed by hand for the key art shot.
-- The camera can not be moved or turned during the simulation, so the shot stays exactly as placed.

cameraComponent = nil;

KeyArtCamera = {}

KeyArtCamera["connect"] = function(gameObject)
    gameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);

    AppStateManager:getCameraManager():setMoveCameraWeight(0);
    AppStateManager:getCameraManager():setRotateCameraWeight(0);

    cameraComponent = gameObject:getCameraComponent();
    cameraComponent:setActivated(true);
end

KeyArtCamera["disconnect"] = function()
    if (nil ~= cameraComponent) then
        cameraComponent:setActivated(false);
    end
    AppStateManager:getGameObjectController():getGameObjectFromName("MainCamera"):getCameraComponent():setActivated(true);

    AppStateManager:getCameraManager():setMoveCameraWeight(1);
    AppStateManager:getCameraManager():setRotateCameraWeight(1);
end
