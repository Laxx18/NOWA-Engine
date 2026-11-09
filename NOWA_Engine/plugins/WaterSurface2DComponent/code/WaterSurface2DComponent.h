/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef WATERSURFACE2DCOMPONENT_H
#define WATERSURFACE2DCOMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"
#include "main/Events.h"

namespace NOWA
{
    /**
     * @brief		A sloshing water surface for a 2.5D side view, like the water in Metroid Dread.
     *				Placed on the same box as the WaterVolumeComponent (underwater look) and the PhysicsBuoyancyComponent (swimming).
     *				The box's world bounding box defines the pool: left/right edge, front/back and the resting water level.
     *
     *				SIMULATION (logic thread)
     *				The surface is a chain of 'Columns' springs along X. Each column has a height and a velocity, is pulled back to the
     *				resting level ('Stiffness'), damped ('Damping') and passes its height difference on to its neighbours ('Wave Speed').
     *				That is the classic 2D water technique: very cheap, and a body that falls in pushes the columns under it down,
     *				which makes waves run to the left and right and reflect at the pool edges. On top of that two small sine waves
     *				('Idle Wave Height', moving with 'Flow Speed') keep the water alive while nothing happens.
     *
     *				With 'Rows' > 1 the springs form a grid over the top of the pool (columns along X, rows from the front to the back edge),
     *				so a body that falls in makes round ripples that run in all directions, also towards the back. Row 0 is the front edge.
     *
     *				Every game object of 'Categories' with a PhysicsActiveComponent is watched. When its position crosses the surface,
     *				the surface gets a splash (strength from its vertical speed), droplets fly, an optional SimpleSoundComponent on this
     *				game object plays, and a Lua closure set via reactOnSplash() is called. Moving along the surface makes a small bow wave.
     *
     *				WETNESS
     *				A body that was in the water gets wet: every DatablockPbsComponent of that game object is mixed towards a wet look
     *				(lower roughness, clear coat, darker diffuse colour). On land it dries within 'Dry Time' seconds and the original
     *				values are restored exactly. Requires DatablockPbsComponents on the wet game object (they clone the datablock per
     *				game object, so only this game object gets wet).
     *
     *				RENDERING (render thread)
     *				One ManualObject in world space with a constant vertex count: a faint front band, the top of the water (front edge to
     *				back edge), a foam line along the front edge and up to MAX_DROPLETS droplets.
     *				The surface closest to the camera also hands its column heights to the WaterVolume/Quad post effect, so the
     *				underwater look ends exactly at the moving surface instead of at the straight top of the box.
     *
     *				Attention: The pool is read from the bounding box when the simulation starts, so the box should not move while playing.
     */
    class EXPORTED WaterSurface2DComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<WaterSurface2DComponent> WaterSurface2DComponentPtr;

        /// Maximum number of droplets in the air at the same time. Part of the constant vertex count.
        static const unsigned int MAX_DROPLETS = 160;
        /// Number of heights handed to the WaterVolume/Quad shader (16 float4).
        static const unsigned int SHADER_HEIGHT_COUNT = 64;

    public:
        WaterSurface2DComponent();

        virtual ~WaterSurface2DComponent();

        /**
         * @see		Ogre::Plugin::install
         */
        virtual void install(const Ogre::NameValuePairList* options) override;

        /**
         * @see		Ogre::Plugin::initialise
         */
        virtual void initialise() override;

        /**
         * @see		Ogre::Plugin::shutdown
         */
        virtual void shutdown() override;

        /**
         * @see		Ogre::Plugin::uninstall
         */
        virtual void uninstall() override;

        /**
         * @see		Ogre::Plugin::getName
         */
        virtual const Ogre::String& getName() const override;

        /**
         * @see		Ogre::Plugin::getAbiCookie
         */
        virtual void getAbiCookie(Ogre::AbiCookie& outAbiCookie) override;

        /**
         * @see		GameObjectComponent::init
         */
        virtual bool init(rapidxml::xml_node<>*& propertyElement) override;

        /**
         * @see		GameObjectComponent::postInit
         */
        virtual bool postInit(void) override;

        /**
         * @see		GameObjectComponent::connect
         */
        virtual bool connect(void) override;

        /**
         * @see		GameObjectComponent::disconnect
         */
        virtual bool disconnect(void) override;

        /**
         * @see		GameObjectComponent::onCloned
         */
        virtual bool onCloned(void) override;

        /**
         * @see		GameObjectComponent::onRemoveComponent
         */
        virtual void onRemoveComponent(void);

        /**
         * @see		GameObjectComponent::getClassName
         */
        virtual Ogre::String getClassName(void) const override;

        /**
         * @see		GameObjectComponent::getParentClassName
         */
        virtual Ogre::String getParentClassName(void) const override;

        /**
         * @see		GameObjectComponent::clone
         */
        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;

        /**
         * @see		GameObjectComponent::update
         */
        virtual void update(Ogre::Real dt, bool notSimulating = false) override;

        /**
         * @see		GameObjectComponent::actualizeValue
         */
        virtual void actualizeValue(Variant* attribute) override;

        /**
         * @see		GameObjectComponent::writeXML
         */
        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        /**
         * @see		GameObjectComponent::setActivated
         */
        virtual void setActivated(bool activated) override;

        /**
         * @see		GameObjectComponent::isActivated
         */
        virtual bool isActivated(void) const override;

        void setColumns(int columns);

        int getColumns(void) const;

        /**
         * @brief		Sets the number of spring rows from the front to the back edge of the pool (1 - 32). 1: only the front edge is simulated
         *				(waves only along X). More: round ripples in all directions. Changing it rebuilds the surface.
         */
        void setRows(int rows);

        int getRows(void) const;

        void setHeadroom(Ogre::Real headroom);

        Ogre::Real getHeadroom(void) const;

        void setStiffness(Ogre::Real stiffness);

        Ogre::Real getStiffness(void) const;

        void setDamping(Ogre::Real damping);

        Ogre::Real getDamping(void) const;

        void setWaveSpeed(Ogre::Real waveSpeed);

        Ogre::Real getWaveSpeed(void) const;

        void setSplashStrength(Ogre::Real splashStrength);

        Ogre::Real getSplashStrength(void) const;

        void setSplashRadius(Ogre::Real splashRadius);

        Ogre::Real getSplashRadius(void) const;

        void setIdleWaveHeight(Ogre::Real idleWaveHeight);

        Ogre::Real getIdleWaveHeight(void) const;

        void setFlowSpeed(Ogre::Real flowSpeed);

        Ogre::Real getFlowSpeed(void) const;

        void setCategories(const Ogre::String& categories);

        Ogre::String getCategories(void) const;

        void setSurfaceColor(const Ogre::Vector4& surfaceColor);

        Ogre::Vector4 getSurfaceColor(void) const;

        void setFrontColor(const Ogre::Vector4& frontColor);

        Ogre::Vector4 getFrontColor(void) const;

        void setFoamColor(const Ogre::Vector4& foamColor);

        Ogre::Vector4 getFoamColor(void) const;

        void setFoamWidth(Ogre::Real foamWidth);

        Ogre::Real getFoamWidth(void) const;

        void setFlowDirection(const Ogre::Vector3& flowDirection);

        Ogre::Vector3 getFlowDirection(void) const;

        void setFrontSheet(bool frontSheet);

        bool getFrontSheet(void) const;

        void setFrontSheetAlpha(Ogre::Real frontSheetAlpha);

        Ogre::Real getFrontSheetAlpha(void) const;

        void setNormalStrength(Ogre::Real normalStrength);

        Ogre::Real getNormalStrength(void) const;

        void setNormalSize(Ogre::Real normalSize);

        Ogre::Real getNormalSize(void) const;

        void setSurfaceRoughness(Ogre::Real surfaceRoughness);

        Ogre::Real getSurfaceRoughness(void) const;

        void setSurfaceFoam(Ogre::Real surfaceFoam);

        Ogre::Real getSurfaceFoam(void) const;

        void setFrontCausticSize(Ogre::Real frontCausticSize);

        Ogre::Real getFrontCausticSize(void) const;

        void setFrontCausticStrength(Ogre::Real frontCausticStrength);

        Ogre::Real getFrontCausticStrength(void) const;

        void setSurfaceFoamSize(Ogre::Real surfaceFoamSize);

        Ogre::Real getSurfaceFoamSize(void) const;

        void setDroplets(bool droplets);

        bool getDroplets(void) const;

        void setWetness(bool wetness);

        bool getWetness(void) const;

        void setWetRoughness(Ogre::Real wetRoughness);

        Ogre::Real getWetRoughness(void) const;

        void setWetClearCoat(Ogre::Real wetClearCoat);

        Ogre::Real getWetClearCoat(void) const;

        void setWetDarkening(Ogre::Real wetDarkening);

        Ogre::Real getWetDarkening(void) const;

        void setDryTime(Ogre::Real dryTime);

        Ogre::Real getDryTime(void) const;

        /**
         * @brief	Lets the surface splash at the given world X position, e.g. for a stone thrown in by Lua.
         * @param[in]	x			The world X position
         * @param[in]	strength	Roughly the falling speed in m/s. 1 = a small drop, 10 = a heavy body falling from high above.
         */
        void splash(Ogre::Real x, Ogre::Real strength);

        /**
         * @brief	Gets the world Y position of the moving water surface at the given world X position, e.g. to let something float on it.
         *			Outside of the pool the resting level is returned.
         */
        Ogre::Real getSurfaceHeightAt(Ogre::Real x) const;

        /**
         * @brief	Gets the resting water level (world Y).
         */
        Ogre::Real getRestingLevel(void) const;

        /**
         * @brief	Sets how wet the given game object is (0 = dry, 1 = just out of the water). It then dries as usual. E.g. for rain.
         */
        void setGameObjectWetness(GameObject* gameObject, Ogre::Real wetness);

        /**
         * @brief	Gets how wet the given game object is (0 = dry, 1 = just out of the water).
         */
        Ogre::Real getGameObjectWetness(GameObject* gameObject) const;

        /**
         * @brief	Sets the Lua closure, which is called on every splash of a watched game object: function(gameObject, strength, entered).
         *			'entered' is true when the game object fell into the water and false when it came out.
         */
        void reactOnSplash(luabind::object closureFunction);

    public:
        /**
         * @see		GameObjectComponent::getStaticClassId
         */
        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("WaterSurface2DComponent");
        }

        /**
         * @see		GameObjectComponent::getStaticClassName
         */
        static Ogre::String getStaticClassName(void)
        {
            return "WaterSurface2DComponent";
        }

        /**
         * @see		GameObjectComponent::canStaticAddComponent
         */
        static bool canStaticAddComponent(GameObject* gameObject);

        /**
         * @see	GameObjectComponent::getStaticInfoText
         */
        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: A sloshing water surface for a 2.5D side view (like Metroid Dread). Put it on the same box as the WaterVolumeComponent "
                   "(underwater look) and the PhysicsBuoyancyComponent (swimming). The box defines the pool. Bodies of 'Categories' with a "
                   "PhysicsActiveComponent make waves and droplets when they fall in or come out, and get wet: their DatablockPbsComponents are "
                   "mixed towards a glossy wet look and dry again on land. An optional SimpleSoundComponent on this game object is played on every "
                   "splash. Lua: splash(x, strength), getSurfaceHeightAt(x), reactOnSplash(function(gameObject, strength, entered)). "
                   "The surface closest to the camera also drives the waterline of the WaterVolumeComponent. "
                   "Requirements: The game object must be an item (mesh), typically a box. Only visible while the simulation runs.";
        }

        /**
         * @see	GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

    public:
        static const Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static const Ogre::String AttrColumns(void)
        {
            return "Columns";
        }
        static const Ogre::String AttrRows(void)
        {
            return "Rows";
        }
        static const Ogre::String AttrHeadroom(void)
        {
            return "Headroom";
        }
        static const Ogre::String AttrStiffness(void)
        {
            return "Stiffness";
        }
        static const Ogre::String AttrDamping(void)
        {
            return "Damping";
        }
        static const Ogre::String AttrWaveSpeed(void)
        {
            return "Wave Speed";
        }
        static const Ogre::String AttrSplashStrength(void)
        {
            return "Splash Strength";
        }
        static const Ogre::String AttrSplashRadius(void)
        {
            return "Splash Radius";
        }
        static const Ogre::String AttrIdleWaveHeight(void)
        {
            return "Idle Wave Height";
        }
        static const Ogre::String AttrFlowSpeed(void)
        {
            return "Flow Speed";
        }
        static const Ogre::String AttrCategories(void)
        {
            return "Categories";
        }
        static const Ogre::String AttrSurfaceColor(void)
        {
            return "Surface Color";
        }
        static const Ogre::String AttrFrontColor(void)
        {
            return "Front Color";
        }
        static const Ogre::String AttrFoamColor(void)
        {
            return "Foam Color";
        }
        static const Ogre::String AttrFoamWidth(void)
        {
            return "Foam Width";
        }
        static const Ogre::String AttrFlowDirection(void)
        {
            return "Flow Direction";
        }
        static const Ogre::String AttrFrontSheet(void)
        {
            return "Front Sheet";
        }
        static const Ogre::String AttrFrontSheetAlpha(void)
        {
            return "Front Sheet Alpha";
        }
        static const Ogre::String AttrNormalStrength(void)
        {
            return "Normal Strength";
        }
        static const Ogre::String AttrNormalSize(void)
        {
            return "Normal Size";
        }
        static const Ogre::String AttrSurfaceRoughness(void)
        {
            return "Surface Roughness";
        }
        static const Ogre::String AttrSurfaceFoam(void)
        {
            return "Surface Foam";
        }
        static const Ogre::String AttrFrontCausticSize(void)
        {
            return "Front Caustic Size";
        }
        static const Ogre::String AttrFrontCausticStrength(void)
        {
            return "Front Caustic Strength";
        }
        static const Ogre::String AttrSurfaceFoamSize(void)
        {
            return "Surface Foam Size";
        }
        static const Ogre::String AttrDroplets(void)
        {
            return "Droplets";
        }
        static const Ogre::String AttrWetness(void)
        {
            return "Wetness";
        }
        static const Ogre::String AttrWetRoughness(void)
        {
            return "Wet Roughness";
        }
        static const Ogre::String AttrWetClearCoat(void)
        {
            return "Wet Clear Coat";
        }
        static const Ogre::String AttrWetDarkening(void)
        {
            return "Wet Darkening";
        }
        static const Ogre::String AttrDryTime(void)
        {
            return "Dry Time";
        }

    private:
        // Values of the lit water (Pbs datablock of the top / front sheet), handed to the render thread every frame
        struct TopLookData
        {
            Ogre::Vector4 colour;
            Ogre::Real normalStrength;
            Ogre::Real roughness;
            Ogre::Real foam;
            // Opacity of the front sheet (own datablock, the player behind a waterfall must stay visible)
            Ogre::Real sheetAlpha;
            // Detail map offset/scale: 0 = big normal layer, 1 = small normal layer, 2 = foam
            Ogre::Vector4 offsetScale[3];

            bool sameMaterial(const TopLookData& other) const
            {
                return this->colour == other.colour && this->normalStrength == other.normalStrength && this->roughness == other.roughness && this->foam == other.foam && this->sheetAlpha == other.sheetAlpha;
            }
        };

        struct SurfaceVertex
        {
            Ogre::Vector3 position;
            Ogre::ColourValue colour;
            // Only used by the top of the water (second section, lit Pbs with normal maps)
            Ogre::Vector3 normal;
            Ogre::Vector3 tangent;
            Ogre::Vector2 uv;
        };

        struct Droplet
        {
            Ogre::Vector3 position;
            Ogre::Vector3 velocity;
            Ogre::Real life;
            Ogre::Real maxLife;
            Ogre::Real size;
            /// Droplets of a splash die when they fall back into the water, drips of a wet body fall until their life is over
            bool diesInWater;
        };

        /// Original values of one DatablockPbsComponent of a wet game object
        struct WetMaterial
        {
            Ogre::Real roughness;
            Ogre::Vector3 diffuseColor;
            Ogre::Real clearCoat;
            Ogre::Real clearCoatRoughness;
        };

        struct WetEntry
        {
            Ogre::Real wetness;
            /// The wetness, which has been written into the datablocks last time. Setters are only called if it changed noticeably.
            Ogre::Real appliedWetness;
            bool inWater;
            Ogre::Real dripTimer;
            std::vector<WetMaterial> originals;
        };

        struct SplashEvent
        {
            unsigned long gameObjectId;
            Ogre::Real strength;
            bool entered;
        };

        struct ShaderSurfaceData
        {
            bool enabled;
            Ogre::Vector4 range;
            Ogre::Real heights[SHADER_HEIGHT_COUNT];
        };

    private:
        void createSurface(void);

        void destroySurface(void);

        /**
         * @brief	Reads the pool bounds from the item's world bounding box (render thread, waited for) and resets the simulation.
         */
        bool readPoolBounds(void);

        void resetSimulation(void);

        void refreshCandidates(void);

        void trackBodies(Ogre::Real dt, std::vector<SplashEvent>& outSplashEvents);

        void simulate(Ogre::Real dt);

        void updateDroplets(Ogre::Real dt);

        void updateWetness(Ogre::Real dt);

        /**
         * @brief	Writes the wet look of the given wetness into all DatablockPbsComponents of the game object. 0 restores the originals exactly.
         */
        void applyWetness(GameObject* gameObject, WetEntry& wetEntry, Ogre::Real wetness);

        void makeWet(GameObject* gameObject, bool inWater);

        void restoreAllWetness(void);

        void spawnDroplets(Ogre::Real x, Ogre::Real y, Ogre::Real strength);

        void spawnDrip(const Ogre::Vector3& position);

        void playSplashSound(Ogre::Real strength);

        void callSplashClosure(const SplashEvent& splashEvent);

        Ogre::Real getIdleHeight(Ogre::Real x) const;

        /**
         * @brief	Height of the moving surface above the resting level at the given world X (simulated + idle waves).
         */
        Ogre::Real getDisplacementAt(Ogre::Real x) const;

        // The displacement at a point of the top (x and z), bilinear between the grid cells. Without rows it is the one of the front edge.
        Ogre::Real getDisplacementAt(Ogre::Real x, Ogre::Real z) const;

        // The world Z of a row: row 0 is the front edge, the last row the back edge.
        Ogre::Real getRowZ(size_t row) const;
        // Distance along Z from a body to a row for splashes and the bow wave: 0 for the rows between the body and the front edge (the camera
        // sees the front edge), else the distance to the back.
        Ogre::Real getSplashDistanceZ(size_t row, Ogre::Real bodyZ) const;
        // How far a splash reaches along Z: the radius, but at least one and a half rows.
        Ogre::Real getSplashReachZ(Ogre::Real radius) const;

        // A splash at a point of the top: the dent spreads as a ring.
        void splashAt(Ogre::Real x, Ogre::Real z, Ogre::Real strength);

        Ogre::Real getColumnX(size_t column) const;

        /**
         * @brief	Builds the vertices: vertices = foam line and droplets (vertex colours only), topVertices = the top of the water (lit Pbs: normals
         *			from the waves, uv in world meters for the scrolling normal maps and foam), frontVertices = the water seen from the side (caustic net),
         *			sheetVertices = the front sheet (lit Pbs like the top, own datablock with 'Front Sheet Alpha').
         */
        void buildVertices(std::vector<SurfaceVertex>& vertices, std::vector<SurfaceVertex>& topVertices, std::vector<SurfaceVertex>& frontVertices, std::vector<SurfaceVertex>& sheetVertices) const;

        size_t getVertexCount(void) const;

        /**
         * @brief	Decides whether this surface drives the WaterVolume/Quad shader (the one closest to the camera does) and fills the data.
         */
        void fillShaderData(ShaderSurfaceData& shaderData, const Ogre::Vector3& cameraPosition);

        /**
         * @brief	RENDER-THREAD ONLY. Uploads the vertices into the ManualObject.
         */
        void uploadVerticesInternal(const std::vector<SurfaceVertex>& vertices, const std::vector<SurfaceVertex>& topVertices, const std::vector<SurfaceVertex>& frontVertices, const std::vector<SurfaceVertex>& sheetVertices,
            const TopLookData& topLook);

        /**
         * @brief	Flow speed along X (Flow Speed times the X part of the normalised Flow Direction): moves the simulated waves and the foam line.
         */
        Ogre::Real getFlowSpeedX(void) const;

        /**
         * @brief	RENDER-THREAD ONLY. Writes the surface data and the camera axes into the WaterVolume/Quad fragment program parameters.
         */
        void applyShaderDataInternal(const ShaderSurfaceData& shaderData, Ogre::Camera* camera);

        /**
         * @brief	Switches the surface coupling of the WaterVolume/Quad shader off, if this surface drives it.
         */
        void releaseShader(void);

        Ogre::String getUpdateClosureId(void) const;

    private:
        Ogre::String name;

        // Pool, read from the item's world bounding box
        bool boundsValid;
        Ogre::Real minX;
        Ogre::Real maxX;
        Ogre::Real bottomY;
        Ogre::Real restY;
        // Top of the box (the mesh), the post shader tells its top face by it
        Ogre::Real boxTopY;
        Ogre::Real frontZ;
        Ogre::Real backZ;

        // Spring grid, row after row: index = row * columnCount + column. Row 0 (the first columnCount entries) is the front edge, so heights[i]
        // with i < columnCount is the front edge as in the old chain.
        std::vector<Ogre::Real> heights;
        std::vector<Ogre::Real> velocities;
        size_t columnCount;
        size_t rowCount;
        Ogre::Real simulationAccumulator;
        Ogre::Real totalTime;

        // Watched bodies: game object id -> position relative to the surface in the last frame
        std::vector<unsigned long> candidateIds;
        Ogre::Real candidateRefreshTimer;
        unsigned int categoryId;
        std::map<unsigned long, Ogre::Real> trackedRelativeY;

        std::map<unsigned long, WetEntry> wetEntries;

        std::vector<Droplet> droplets;

        luabind::object splashClosureFunction;
        Ogre::Real baseSoundVolume;

        // Render thread objects
        Ogre::SceneNode* surfaceNode;
        Ogre::ManualObject* manualObject;
        bool manualObjectBegun;
        Ogre::String datablockName;
        // The top of the water: an own section of the ManualObject with a lit Pbs datablock (normal maps, transparent)
        Ogre::String topDatablockName;
        // The water seen from the side, below the surface: an own section with an unlit datablock and the caustic texture, tinted by 'Front Color'
        Ogre::String frontDatablockName;
        // The front sheet (waterfall): an own section with a clone of the top datablock, so it can be more transparent than the top
        Ogre::String sheetDatablockName;
        // Render thread only: the values last written into the Pbs datablock
        TopLookData appliedTopLook;
        bool topLookApplied;
        size_t builtVertexCount;
        Ogre::MaterialPtr waterVolumeMaterial;

        Variant* activated;
        Variant* columns;
        Variant* rows;
        Variant* headroom;
        Variant* stiffness;
        Variant* damping;
        Variant* waveSpeed;
        Variant* splashStrength;
        Variant* splashRadius;
        Variant* idleWaveHeight;
        Variant* flowSpeed;
        Variant* categories;
        Variant* surfaceColor;
        Variant* frontColor;
        Variant* foamColor;
        Variant* foamWidth;
        Variant* flowDirection;
        Variant* frontSheet;
        Variant* frontSheetAlpha;
        Variant* normalStrength;
        Variant* normalSize;
        Variant* surfaceRoughness;
        Variant* surfaceFoam;
        Variant* surfaceFoamSize;
        Variant* frontCausticSize;
        Variant* frontCausticStrength;
        Variant* dropletsEnabled;
        Variant* wetnessEnabled;
        Variant* wetRoughness;
        Variant* wetClearCoat;
        Variant* wetDarkening;
        Variant* dryTime;
    };

}; // namespace end

#endif
