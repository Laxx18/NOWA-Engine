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
-- of the level music of the GameState (getLevelMusic(), see LEVEL_MUSIC in init.lua). The bass drives the inside (pulse),
-- the midrange and snare let the border of the bubble swing (ripple). Optional: without a CustomVolumeComponent nothing happens.
local customVolume = nil;
-- The file of the music, for which the spectrum analysis has been enabled. Another file (other music) enables it again.
local musicFileName = nil;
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

local function updateMusicPulse(dt)
    if (nil == customVolume) then
        do return end;
    end

    -- getLevelMusic only exists in the game (GameState), not in the editor.
    if (nil == getLevelMusic) then
        do return end;
    end

    -- Attention: the music is got again each frame and never kept, because the GameState destroys it, when another music starts.
    local musicSound = getLevelMusic();
    if (nil == musicSound) then
        musicFileName = nil;
        do return end;
    end

    local fileName = musicSound:getFileName();
    if (fileName ~= musicFileName) then
        musicFileName = fileName;
        bassPeak = 0;
        midPeak = 0;
        -- Processing size 1024, 20 bands, Hanning window, linear, a little smoothing. Needs a streamed sound.
        -- The enums are bound inside the class AudioProcessor, so in Lua they are AudioProcessor.LINEAR, AudioProcessor.LOW_BASS etc.
        musicSound:enableSpectrumAnalysis(true, 1024, 20, MathWindows.HANNING, AudioProcessor.LINEAR, 0.3);
    end

    local bass = musicSound:getSpectrumAreaIntensity(AudioProcessor.LOW_BASS) + musicSound:getSpectrumAreaIntensity(AudioProcessor.DEEP_BASS);

    bassPeak = math.max(bassPeak - BASS_PEAK_DECAY * bassPeak * dt, bass);
    if (bassPeak > BASS_PEAK_MIN) then
        -- kick only raises the pulse, the 'Pulse Release' of the component lets it fall back in between
        customVolume:kick((bass / bassPeak) ^ BASS_CURVE);
    end

    if (true == musicSound:isSpectrumArea(AudioProcessor.KICK_DRUM)) then
        customVolume:kick(BEAT_KICK);
    end

    local mid = musicSound:getSpectrumAreaIntensity(AudioProcessor.LOWER_MIDRANGE) + musicSound:getSpectrumAreaIntensity(AudioProcessor.MIDDLE_MIDRANGE)
              + musicSound:getSpectrumAreaIntensity(AudioProcessor.UPPER_MIDRANGE);

    midPeak = math.max(midPeak - MID_PEAK_DECAY * midPeak * dt, mid);
    if (midPeak > MID_PEAK_MIN) then
        -- kickRipple only raises the ripple, the 'Pulse Release' of the component lets it fall back in between
        customVolume:kickRipple((mid / midPeak) ^ MID_CURVE);
    end

    if (true == musicSound:isSpectrumArea(AudioProcessor.SNARE_DRUM)) then
        customVolume:kickRipple(BEAT_RIPPLE);
    end
end

-- Sound and particle effect named "Save" on the save point game object. Both optional, a missing one is written to the log.
-- Started BEFORE the save is written: formerly they came after saveGame, so an error in there swallowed them.
-- setActivated(false) first, so a second save restarts them - setActivated(true) on an already activated component does nothing.
local function playSaveEffects()
    local saveSound = savepoint:getSimpleSoundComponentFromName("Save");
    if (nil ~= saveSound) then
        saveSound:setActivated(false);
        saveSound:setActivated(true);
    else
        log("[Savepoint] '" .. savepoint:getName() .. "' has no SimpleSoundComponent with the name 'Save'.");
    end

    local saveParticle = savepoint:getParticleFxComponentFromName("Save");
    if (nil ~= saveParticle) then
        saveParticle:setActivated(false);
        saveParticle:setActivated(true);
    else
        log("[Savepoint] '" .. savepoint:getName() .. "' has no ParticleFxComponent with the name 'Save'.");
    end
end

Savepoint = {}

Savepoint["connect"] = function(gameObject)
	savepoint = AppStateManager:getGameObjectController():castGameObject(gameObject);
    mainGameObject = AppStateManager:getGameObjectController():getGameObjectFromId(MAIN_GAMEOBJECT_ID);
    cooldown = SAVE_COOLDOWN;

    customVolume = savepoint:getCustomVolumeComponent();
    musicFileName = nil;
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

        playSaveEffects();

        -- Attributes (energy, strength, experience, level, coins, killed enemies) go from the working copy into
        -- the global values, together with everything that is a world flag already (bosses, items, levers,
        -- abilities). The name of THIS game object tells the save game where the player comes back, it has to
        -- be listed in SAVEPOINTS in init.lua.
        -- In a pcall, so an error in the save shows up in the log instead of silently ending this closure.
        local success, errorMessage = pcall(saveGame, mainGameObject:getAttributesComponent(), savepoint:getName());
        if (false == success) then
            log("[Savepoint] Saving at '" .. savepoint:getName() .. "' failed: " .. toString(errorMessage));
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
    musicFileName = nil;
end
