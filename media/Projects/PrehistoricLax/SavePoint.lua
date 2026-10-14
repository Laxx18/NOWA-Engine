module("Savepoint", package.seeall);
-- Scene: Level5

require("init");

local savepoint = nil;
local mainGameObject = nil;

-- Without a pause the trigger would save again and again while the player stands in it or jitters on
-- its border. It also starts non zero on purpose: after a death the save game is loaded and the player
-- stands INSIDE this trigger again, that must not write the save a second time right away.
local cooldown = 0;
local SAVE_COOLDOWN = 3.0;

-- The bubble swings with the level music: the CustomVolumeComponent of this game object is fed with the spectrum analysis
-- of the music's SimpleSoundComponent. The bass drives the inside (pulse), the midrange and snare let the border of the
-- bubble swing (ripple). Optional: without a CustomVolumeComponent nothing happens.
local customVolume = nil;
local musicSound = nil;
-- The music is searched in update, because its sound only exists once its game object is connected.
local musicSearchTimer = 0;
local MUSIC_SEARCH_INTERVAL = 0.5;
-- The spectrum levels have no fixed range, so the bass is measured against its own recent peak (auto gain).
local bassPeak = 0;
local BASS_PEAK_DECAY = 0.5;      -- per second, how fast the remembered peak falls (lets quiet parts swing too)
local BASS_PEAK_MIN = 0.0001;     -- below that it counts as silence
local BASS_CURVE = 2.0;           -- > 1 emphasizes the peaks, so the bubble beats instead of humming
local BEAT_KICK = 1.0;            -- pulse on a detected kick drum beat
-- The midrange (voices, melody, snare) moves the border of the bubble, measured against its own peak like the bass.
local midPeak = 0;
local MID_PEAK_DECAY = 0.5;       -- per second
local MID_PEAK_MIN = 0.0001;      -- below that it counts as silence
local MID_CURVE = 1.5;            -- > 1 emphasizes the peaks
local BEAT_RIPPLE = 1.0;          -- ripple on a detected snare drum beat

-- The level music: the SimpleSoundComponent "BackgroundMusic" on the game object with the tag "Boundary".
-- Attention: the table of getGameObjectsFromTagName starts at index 0.
local function findMusicSound()
    local gameObjects = AppStateManager:getGameObjectController():getGameObjectsFromTagName("Boundary");
    for i = 0, #gameObjects do
        local gameObject = gameObjects[i];
        if (nil ~= gameObject) then
            local sound = gameObject:getSimpleSoundComponentFromName("BackgroundMusic");
            if (nil ~= sound) then
                return sound;
            end
        end
    end
    return nil;
end

local function updateMusicPulse(dt)
    if (nil == customVolume) then
        do return end;
    end

    if (nil == musicSound) then
        musicSearchTimer = musicSearchTimer - dt;
        if (musicSearchTimer > 0) then
            do return end;
        end
        musicSearchTimer = MUSIC_SEARCH_INTERVAL;

        musicSound = findMusicSound();
        if (nil == musicSound) then
            do return end;
        end
        -- Processing size 1024, 20 bands, Hanning window, linear, a little smoothing. Needs a streamed sound.
        musicSound:enableSpectrumAnalysis(true, 1024, 20, MathWindows.HANNING, SpectrumPreparationType.LINEAR, 0.3);
    end

    local bass = musicSound:getSpectrumAreaIntensity(SpectrumArea.LOW_BASS) + musicSound:getSpectrumAreaIntensity(SpectrumArea.DEEP_BASS);

    bassPeak = math.max(bassPeak - BASS_PEAK_DECAY * bassPeak * dt, bass);
    if (bassPeak > BASS_PEAK_MIN) then
        -- kick only raises the pulse, the 'Pulse Release' of the component lets it fall back in between
        customVolume:kick((bass / bassPeak) ^ BASS_CURVE);
    end

    if (true == musicSound:isSpectrumArea(SpectrumArea.KICK_DRUM)) then
        customVolume:kick(BEAT_KICK);
    end

    local mid = musicSound:getSpectrumAreaIntensity(SpectrumArea.LOWER_MIDRANGE) + musicSound:getSpectrumAreaIntensity(SpectrumArea.MIDDLE_MIDRANGE)
              + musicSound:getSpectrumAreaIntensity(SpectrumArea.UPPER_MIDRANGE);

    midPeak = math.max(midPeak - MID_PEAK_DECAY * midPeak * dt, mid);
    if (midPeak > MID_PEAK_MIN) then
        -- kickRipple only raises the ripple, the 'Pulse Release' of the component lets it fall back in between
        customVolume:kickRipple((mid / midPeak) ^ MID_CURVE);
    end

    if (true == musicSound:isSpectrumArea(SpectrumArea.SNARE_DRUM)) then
        customVolume:kickRipple(BEAT_RIPPLE);
    end
end

Savepoint = {}

Savepoint["connect"] = function(gameObject)
	savepoint = AppStateManager:getGameObjectController():castGameObject(gameObject);
    mainGameObject = AppStateManager:getGameObjectController():getGameObjectFromId(MAIN_GAMEOBJECT_ID);
    cooldown = SAVE_COOLDOWN;

    customVolume = savepoint:getCustomVolumeComponent();
    musicSound = nil;
    musicSearchTimer = 0;
    bassPeak = 0;
    midPeak = 0;

    local physicsTriggerComponent = savepoint:getPhysicsTriggerComponent();
    
    physicsTriggerComponent:reactOnEnter(function(visitorGameObject)
        -- Never write a save game while testing in the editor.
        if (false == Core:isGame()) then
            do return end;
        end
	
          visitorGameObject = AppStateManager:getGameObjectController():castGameObject(visitorGameObject);
		  
        -- Enemies, eggs and everything else that flies through the trigger must not save.
        if (visitorGameObject:getName() ~= PLAYER_NAME) then
            do return end;
        end

        if (cooldown > 0) then
            do return end;
        end
        cooldown = SAVE_COOLDOWN;

        -- Attributes (energy, strength, experience, level, coins, killed enemies) go from the working copy into
        -- the global values, together with everything that is a world flag already (bosses, items, levers,
        -- abilities). The name of THIS game object tells the save game where the player comes back, it has to
        -- be listed in SAVEPOINTS in init.lua.
        saveGame(mainGameObject:getAttributesComponent(), savepoint:getName());

        -- Optional: add a sound component named "Save" to the save point game object.
        local saveSound = savepoint:getSimpleSoundComponentFromName("Save");
        if (nil ~= saveSound) then
            saveSound:setActivated(true);
		end
    end);
end

Savepoint["update"] = function(dt)
    if (cooldown > 0) then
        cooldown = cooldown - dt;
    end

    updateMusicPulse(dt);
end

Savepoint["disconnect"] = function()
    savepoint = nil;
    mainGameObject = nil;
    customVolume = nil;
    musicSound = nil;
end
