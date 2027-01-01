#include "NOWAPrecompiled.h"
#include "PlanetTerraComponent.h"
#include "editor/EditorManager.h"
#include "gameobject/DatablockPbsComponent.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/PhysicsArtifactComponent.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "main/InputDeviceCore.h"
#include "main/ProcessManager.h"
#include "modules/GraphicsModule.h"
#include "modules/LuaScriptApi.h"
#include "utilities/MathHelper.h"
#include "utilities/XMLConverter.h"

#include "OgreAbiUtils.h"
#include "OgreBitwise.h"
#include "OgreImage2.h"
#include "OgreLogManager.h"
#include "OgreMesh2Serializer.h"

#include "OgreHlmsPbsDatablock.h"
#include "OgreStagingTexture.h"
#include "OgreSubMesh2.h"
#include "OgreTextureGpuManager.h"
#include "Vao/OgreVaoManager.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <random>
#include <system_error>
#include <thread>

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    // =========================================================================
    //  Constructor / Destructor
    // =========================================================================

    PlanetTerraComponent::PlanetTerraComponent() : PlanetTerraComponentBase(), name("PlanetTerraComponent"), hasModifiedData(false)
    {
        this->activated = new Variant(PlanetTerraComponent::AttrActivated(), true, this->attributes);
        this->radius = new Variant(PlanetTerraComponent::AttrRadius(), 50.0f, this->attributes);
        this->segmentsH = new Variant(PlanetTerraComponent::AttrSegmentsH(), static_cast<unsigned int>(64), this->attributes);
        this->segmentsV = new Variant(PlanetTerraComponent::AttrSegmentsV(), static_cast<unsigned int>(64), this->attributes);
        this->blendTexSize = new Variant(PlanetTerraComponent::AttrBlendTexSize(), static_cast<unsigned int>(1024), this->attributes);
        this->datablock = new Variant(PlanetTerraComponent::AttrDatablock(), PlanetTerraComponent::DefaultMaterialName(), this->attributes);
        this->editMode = new Variant(PlanetTerraComponent::AttrEditMode(), std::vector<Ogre::String>{"Sculpt", "Paint"}, this->attributes);
        this->brushMode = new Variant(PlanetTerraComponent::AttrBrushMode(), std::vector<Ogre::String>{"Pull", "Push", "Smooth", "Flatten", "Inflate"}, this->attributes);
        this->paintLayer = new Variant(PlanetTerraComponent::AttrPaintLayer(), std::vector<Ogre::String>{"0", "1", "2", "3"}, this->attributes);
        // Default to layer 1: layer 0 is the base texture (always active via blend R=1).
        // User paints layer 1 (G channel) onto the base.
        this->paintLayer->setListSelectedValue("1");
        this->brushName = new Variant(PlanetTerraComponent::AttrBrushName(), this->attributes);
        this->brushSize = new Variant(PlanetTerraComponent::AttrBrushSize(), 30.0f, this->attributes);
        this->brushIntensity = new Variant(PlanetTerraComponent::AttrBrushIntensity(), 0.5f, this->attributes);
        this->brushFalloff = new Variant(PlanetTerraComponent::AttrBrushFalloff(), 2.0f, this->attributes);
        this->bakeMesh = new Variant(PlanetTerraComponent::AttrBakeMesh(), Ogre::String("Bake Mesh"), this->attributes);
        this->activated->setDescription("Enable / disable planet edit mode.");
        this->radius->setDescription("Planet radius in world units.");
        this->segmentsH->setDescription("Horizontal (longitude) tessellation. Higher = more detail. Must be >= 4.");
        this->segmentsV->setDescription("Vertical (latitude) tessellation. Higher = more detail. Must be >= 4.");
        this->blendTexSize->setDescription("Blend-weight texture resolution (square, RGBA8).\n"
                                           "R = detail layer 0 weight, G = layer 1, B = layer 2, A = layer 3.\n"
                                           "Wired automatically to PBSM_DETAIL_WEIGHT on the sibling DatablockPbsComponent.\n"
                                           "DatablockPbsComponent starts with PlanetTerraDefaultMaterial (4 terrain layers). "
                                           "Change detail0..3 textures there to customize terrain appearance.");
        this->editMode->setDescription("Sculpt: move vertices with the brush. Paint: paint terrain layer blend weights.");
        this->brushMode->setDescription("Pull=raise, Push=lower, Smooth=average, Flatten=level, Inflate=puff outward.");
        this->paintLayer->setDescription("Which blend texture channel the paint brush writes to:\n"
                                         "  0 = R → detail0 (base terrain, active everywhere by default)\n"
                                         "  1 = G → detail1\n"
                                         "  2 = B → detail2\n"
                                         "  3 = A → detail3");
        this->brushName->setDescription("Brush mask image. White = full strength, black = no effect.");
        this->brushSize->setDescription("Brush radius:\n  Sculpt mode: world units.\n  Paint mode: blend-texture pixels.");
        this->brushIntensity->setDescription("Brush strength per stroke application (0..1).");
        this->brushFalloff->setDescription("Falloff exponent. Higher = sharper edge.");
        this->bakeMesh->setDescription("Exports the current planet to a static .mesh file in the scene folder "
                                       "and generates LOD levels. Baking does NOT remove this component.");
        this->bakeMesh->addUserData(GameObject::AttrActionExec());
        this->bakeMesh->addUserData(GameObject::AttrActionNeedRefresh());
        this->bakeMesh->addUserData(GameObject::AttrActionExecId(), PlanetTerraComponent::ActionBakeMesh());

        this->detailUVScale = new Variant(PlanetTerraComponent::AttrDetailUVScale(), 128.0f, this->attributes);
        this->detailUVScale->setDescription("UV tiling scale for all detail texture layers (diffuse + normal maps). "
                                            "Higher = more tiling = smaller apparent texture on the sphere. "
                                            "Formula: sphere_circumference / desired_tile_size_in_metres. "
                                            "Radius 50 (circumference ~314m): 128 = ~2.5m per tile, 64 = ~5m per tile.");

        this->baseUVScale = new Variant(PlanetTerraComponent::AttrBaseUVScale(), 128.0f, this->attributes);
        this->baseUVScale->setDescription("UV tiling scale for the main diffuse and normal texture (UV set 1). "
                                          "1 = tiles once across the whole sphere (good from-orbit look). "
                                          "Set 64 for a radius-50 planet to tile every ~5m for close-up base terrain. "
                                          "Changing this triggers a mesh rebuild.");

        // ── Detail NM textures ────────────────────────────────────────────────
        // These are NOT loaded via the material JSON (doing so causes @piece blocks
        // to be emitted literally as HLSL code → shader crash). They are set here
        // as configurable Variants and applied programmatically in wireBlend.
        this->detail0NMTextureName = new Variant(PlanetTerraComponent::AttrDetail0NMTextureName(), Ogre::String("adesert_cracks_n.dds"), this->attributes);
        this->detail0NMTextureName->setDescription("BC5_SNORM DDS normal map for detail layer 0.");
        this->addAttributeFilePathData(detail0NMTextureName);

        this->detail1NMTextureName = new Variant(PlanetTerraComponent::AttrDetail1NMTextureName(), Ogre::String("grass_green_n.dds"), this->attributes);
        this->detail1NMTextureName->setDescription("BC5_SNORM DDS normal map for detail layer 1.");
        this->addAttributeFilePathData(detail1NMTextureName);

        this->detail2NMTextureName = new Variant(PlanetTerraComponent::AttrDetail2NMTextureName(), Ogre::String("island_sand_n.dds"), this->attributes);
        this->detail2NMTextureName->setDescription("BC5_SNORM DDS normal map for detail layer 2.");
        this->addAttributeFilePathData(detail2NMTextureName);

        this->detail3NMTextureName = new Variant(PlanetTerraComponent::AttrDetail3NMTextureName(), Ogre::String("mntn_black_n.dds"), this->attributes);
        this->detail3NMTextureName->setDescription("BC5_SNORM DDS normal map for detail layer 3.");
        this->addAttributeFilePathData(detail3NMTextureName);

        // ── Planet LOD (cube-sphere chunk quadtree, active while simulating) ──
        this->lodEnabled = new Variant(PlanetTerraComponent::AttrLodEnabled(), true, this->attributes);
        this->lodEnabled->setDescription("Cube-sphere chunk quadtree while simulating: fine terrain near the camera, coarse far away. "
                                         "Mountain shape = today's planet heights (smoothly interpolated) plus small detail octaves. "
                                         "In the editor the classic mesh is shown and sculpted.");

        this->lodTargetQuadSize = new Variant(PlanetTerraComponent::AttrLodTargetQuadSize(), 2.0f, this->attributes);
        this->lodTargetQuadSize->setDescription("Edge length of one quad at the finest LOD level in metres. "
                                                "The quadtree depth is derived per planet from the radius (32 quads per chunk).");
        this->lodTargetQuadSize->setConstraints(0.25f, 100.0f);

        this->lodSplitFactor = new Variant(PlanetTerraComponent::AttrLodSplitFactor(), 2.0f, this->attributes);
        this->lodSplitFactor->setDescription("A chunk is split when the camera is closer than factor * chunk edge length. Higher = finer further away, more chunks.");
        this->lodSplitFactor->setConstraints(1.0f, 8.0f);

        this->lodDetailAmplitude = new Variant(PlanetTerraComponent::AttrLodDetailAmplitude(), 1.5f, this->attributes);
        this->lodDetailAmplitude->setDescription("Height of the fine detail noise on top of the planet shape in metres (0 = off). Invisible from orbit.");
        this->lodDetailAmplitude->setConstraints(0.0f, 50.0f);

        this->lodDetailWavelength = new Variant(PlanetTerraComponent::AttrLodDetailWavelength(), 32.0f, this->attributes);
        this->lodDetailWavelength->setDescription("Largest wavelength of the detail noise in metres. Octaves go down to 2x the quad size.");
        this->lodDetailWavelength->setConstraints(1.0f, 1000.0f);

        this->lodTextureTileSize = new Variant(PlanetTerraComponent::AttrLodTextureTileSize(), 4.0f, this->attributes);
        this->lodTextureTileSize->setDescription("Texture tile size in metres on LOD chunks for the base and the 4 detail layers "
                                                 "(replaces Base/Detail UV Scale while the LOD runs). The blend map stays as painted.");
        this->lodTextureTileSize->setConstraints(0.25f, 1000.0f);

        this->lodChunksPerFrame = new Variant(PlanetTerraComponent::AttrLodChunksPerFrame(), static_cast<unsigned int>(4), this->attributes);
        this->lodChunksPerFrame->setDescription("Maximum LOD chunk meshes built per frame (CPU on the logic thread, upload on the render thread).");
        this->lodChunksPerFrame->setConstraints(1u, 64u);

        this->lodTextureDetailDistance = new Variant(PlanetTerraComponent::AttrLodTextureDetailDistance(), 40.0f, this->attributes);
        this->lodTextureDetailDistance->setDescription("Chunks whose edge is longer than this (metres) get a coarser texture tiling (doubled per level). "
                                                       "Avoids the tiling grid visible from far away; only near chunks use 'Texture Tile Size'.");
        this->lodTextureDetailDistance->setConstraints(1.0f, 100000.0f);

        this->lodCollisionDistance = new Variant(PlanetTerraComponent::AttrLodCollisionDistance(), 120.0f, this->attributes);
        this->lodCollisionDistance->setDescription("While the planet stands still (landed): exact collision tiles matching the visible LOD surface "
                                                   "within this distance around the camera, the PhysicsArtifact hull is replaced by a hull slightly below the surface. "
                                                   "0 = keep the PhysicsArtifact hull.");
        this->lodCollisionDistance->setConstraints(0.0f, 2000.0f);

        // ── Craters (LOD surface, e.g. moons) ─────────────────────────────────
        this->craterDensity = new Variant(PlanetTerraComponent::AttrCraterDensity(), 0.0f, this->attributes);
        this->craterDensity->setDescription("Craters in all sizes on the LOD surface (e.g. moons): share of the crater cells that hold a crater, 0 = no craters. "
                                            "Bowl, raised rim, flat floor and central peaks on the big ones. Only visible while simulating (LOD), "
                                            "collision, landing and foliage use the same surface.");
        this->craterDensity->setConstraints(0.0f, 1.0f);

        this->craterMaxRadius = new Variant(PlanetTerraComponent::AttrCraterMaxRadius(), 120.0f, this->attributes);
        this->craterMaxRadius->setDescription("Radius of the biggest craters in metres. Every smaller size level halves the radius down to 'Crater Min Radius'.");
        this->craterMaxRadius->setConstraints(2.0f, 5000.0f);

        this->craterMinRadius = new Variant(PlanetTerraComponent::AttrCraterMinRadius(), 4.0f, this->attributes);
        this->craterMinRadius->setDescription("Radius of the smallest craters in metres. Chunks also skip craters narrower than about 3 of their quads.");
        this->craterMinRadius->setConstraints(0.5f, 1000.0f);

        this->craterDepth = new Variant(PlanetTerraComponent::AttrCraterDepth(), 0.35f, this->attributes);
        this->craterDepth->setDescription("Crater depth relative to its radius (0.35 = a 10 m crater is up to 3.5 m deep). Big craters are a bit shallower.");
        this->craterDepth->setConstraints(0.05f, 1.0f);

        this->craterSeed = new Variant(PlanetTerraComponent::AttrCraterSeed(), static_cast<unsigned int>(0), this->attributes);
        this->craterSeed->setDescription("Seed of the crater layout, mixed with the game object id. Change it to get other craters.");

        // ── Canyons (LOD surface) ─────────────────────────────────────────────
        this->canyonCoverage = new Variant(PlanetTerraComponent::AttrCanyonCoverage(), 0.0f, this->attributes);
        this->canyonCoverage->setDescription("Share of the planet surface that lies in canyon regions, 0 = no canyons. Inside a region a network of branching canyons "
                                             "with stepped walls is cut into the terrain (and mesa terraces if 'Mesa Step Height' > 0). Only visible while simulating (LOD), "
                                             "collision, landing and foliage use the same surface.");
        this->canyonCoverage->setConstraints(0.0f, 1.0f);

        this->canyonScale = new Variant(PlanetTerraComponent::AttrCanyonScale(), 1200.0f, this->attributes);
        this->canyonScale->setDescription("Typical distance between two canyons of the network in metres. The canyon regions are about 4 times bigger.");
        this->canyonScale->setConstraints(20.0f, 20000.0f);

        this->canyonWidth = new Variant(PlanetTerraComponent::AttrCanyonWidth(), 120.0f, this->attributes);
        this->canyonWidth->setDescription("Width of a main canyon from rim to rim in metres (about, it varies along the canyon). Side canyons are narrower. The flat floor is about a third of it.");
        this->canyonWidth->setConstraints(2.0f, 5000.0f);

        this->canyonDepth = new Variant(PlanetTerraComponent::AttrCanyonDepth(), 60.0f, this->attributes);
        this->canyonDepth->setDescription("Depth of the canyon floor below the surrounding terrain in metres.");
        this->canyonDepth->setConstraints(0.0f, 2000.0f);

        this->canyonTerraceSteps = new Variant(PlanetTerraComponent::AttrCanyonTerraceSteps(), static_cast<unsigned int>(4), this->attributes);
        this->canyonTerraceSteps->setDescription("Number of steps (benches) in the canyon walls, 0 = smooth walls.");
        this->canyonTerraceSteps->setConstraints(0u, 16u);

        this->canyonTerraceSharpness = new Variant(PlanetTerraComponent::AttrCanyonTerraceSharpness(), 0.6f, this->attributes);
        this->canyonTerraceSharpness->setDescription("Share of every step that is flat: 0 = smooth slope, 0.9 = wide flat benches with steep risers. "
                                                     "Also used for the mesa terraces.");
        this->canyonTerraceSharpness->setConstraints(0.0f, 0.95f);

        this->mesaStepHeight = new Variant(PlanetTerraComponent::AttrMesaStepHeight(), 0.0f, this->attributes);
        this->mesaStepHeight->setDescription("Height of the terrain terraces in the canyon regions in metres (mesas, table mountains, stepped hills), 0 = no terraces. "
                                             "Works on the planet shape, so steeper mountains give more and narrower steps.");
        this->mesaStepHeight->setConstraints(0.0f, 1000.0f);

        this->canyonSeed = new Variant(PlanetTerraComponent::AttrCanyonSeed(), static_cast<unsigned int>(0), this->attributes);
        this->canyonSeed->setDescription("Seed of the canyon layout, mixed with the game object id. Change it to get other canyons.");

        // ── Constraints ───────────────────────────────────────────────────────
        this->radius->setConstraints(10.0f, 50000.0f);
        this->segmentsH->setConstraints(4u, 512u);
        this->segmentsV->setConstraints(4u, 512u);
        this->blendTexSize->setConstraints(0u, 4096u);
        this->detailUVScale->setConstraints(1.0f, 1024.0f);
        this->baseUVScale->setConstraints(0.1f, 512.0f);
        this->brushSize->setConstraints(1.0f, 2000.0f);
        this->brushIntensity->setConstraints(0.001f, 1.0f);
        this->brushFalloff->setConstraints(0.1f, 10.0f);
    }

    PlanetTerraComponent::~PlanetTerraComponent()
    {
    }

    void PlanetTerraComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<PlanetTerraComponent>(PlanetTerraComponent::getStaticClassId(), PlanetTerraComponent::getStaticClassName());
    }

    void PlanetTerraComponent::initialise()
    {
    }
    void PlanetTerraComponent::shutdown()
    {
    }
    void PlanetTerraComponent::uninstall()
    {
    }

    void PlanetTerraComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    const Ogre::String& PlanetTerraComponent::getName() const
    {
        return this->name;
    }

    Ogre::String PlanetTerraComponent::getClassName() const
    {
        return "PlanetTerraComponent";
    }

    Ogre::String PlanetTerraComponent::getParentClassName() const
    {
        return "GameObjectComponent";
    }

    bool PlanetTerraComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrActivated())
        {
            activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrRadius())
        {
            radius->setValue(XMLConverter::getAttribReal(propertyElement, "data", 500.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrSegmentsH())
        {
            segmentsH->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data", 64u));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrSegmentsV())
        {
            segmentsV->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data", 64u));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrBlendTexSize())
        {
            blendTexSize->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data", 1024u));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrBrushName())
        {
            brushName->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrBrushSize())
        {
            brushSize->setValue(XMLConverter::getAttribReal(propertyElement, "data", 30.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrBrushIntensity())
        {
            brushIntensity->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.5f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrBrushFalloff())
        {
            brushFalloff->setValue(XMLConverter::getAttribReal(propertyElement, "data", 2.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrDetailUVScale())
        {
            detailUVScale->setValue(XMLConverter::getAttribReal(propertyElement, "data", 128.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrBaseUVScale())
        {
            baseUVScale->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrLodEnabled())
        {
            this->lodEnabled->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrLodTargetQuadSize())
        {
            this->lodTargetQuadSize->setValue(XMLConverter::getAttribReal(propertyElement, "data", 2.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrLodSplitFactor())
        {
            this->lodSplitFactor->setValue(XMLConverter::getAttribReal(propertyElement, "data", 2.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrLodDetailAmplitude())
        {
            this->lodDetailAmplitude->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1.5f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrLodDetailWavelength())
        {
            this->lodDetailWavelength->setValue(XMLConverter::getAttribReal(propertyElement, "data", 32.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrLodTextureTileSize())
        {
            this->lodTextureTileSize->setValue(XMLConverter::getAttribReal(propertyElement, "data", 4.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrLodChunksPerFrame())
        {
            this->lodChunksPerFrame->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data", 4u));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrLodTextureDetailDistance())
        {
            this->lodTextureDetailDistance->setValue(XMLConverter::getAttribReal(propertyElement, "data", 40.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrLodCollisionDistance())
        {
            this->lodCollisionDistance->setValue(XMLConverter::getAttribReal(propertyElement, "data", 120.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrCraterDensity())
        {
            this->craterDensity->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrCraterMaxRadius())
        {
            this->craterMaxRadius->setValue(XMLConverter::getAttribReal(propertyElement, "data", 120.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrCraterMinRadius())
        {
            this->craterMinRadius->setValue(XMLConverter::getAttribReal(propertyElement, "data", 4.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrCraterDepth())
        {
            this->craterDepth->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.35f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrCraterSeed())
        {
            this->craterSeed->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data", 0u));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrCanyonCoverage())
        {
            this->canyonCoverage->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrCanyonScale())
        {
            this->canyonScale->setValue(XMLConverter::getAttribReal(propertyElement, "data", 1200.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrCanyonWidth())
        {
            this->canyonWidth->setValue(XMLConverter::getAttribReal(propertyElement, "data", 120.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrCanyonDepth())
        {
            this->canyonDepth->setValue(XMLConverter::getAttribReal(propertyElement, "data", 60.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrCanyonTerraceSteps())
        {
            this->canyonTerraceSteps->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data", 4u));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrCanyonTerraceSharpness())
        {
            this->canyonTerraceSharpness->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.6f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrMesaStepHeight())
        {
            this->mesaStepHeight->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrCanyonSeed())
        {
            this->canyonSeed->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data", 0u));
            propertyElement = propertyElement->next_sibling("property");
        }

        this->planetLoadedFromFile = true;
        return true;
    }

    bool PlanetTerraComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlanetTerraComponent] Init for game object: " + this->gameObjectPtr->getName());

        {
            Ogre::StringVectorPtr brushNames = Ogre::ResourceGroupManager::getSingleton().findResourceNames("Brushes", "*.png");
            std::vector<Ogre::String> brushList;
            if (brushNames.get())
            {
                for (const auto& f : *brushNames)
                {
                    brushList.push_back(f);
                }
            }
            if (!brushList.empty())
            {
                brushName->setValue(brushList);
                brushName->setListSelectedValue(brushList[0]);
            }
            brushName->addUserData(GameObject::AttrActionImage());
        }

        // Scene-level raycast query for mouse picking
        rayQuery = this->gameObjectPtr->getSceneManager()->createRayQuery(Ogre::Ray(), GameObjectController::ALL_CATEGORIES_ID);
        rayQuery->setSortByDistance(true);

        // Subscribe to editor events
        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &PlanetTerraComponent::handleNewComponent), EventDataNewComponent::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &PlanetTerraComponent::handleMeshModifyMode), EventDataEditorMode::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &PlanetTerraComponent::handleGameObjectSelected), EventDataGameObjectSelected::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &PlanetTerraComponent::handleComponentManuallyDeleted), EventDataDeleteComponent::getStaticEventType());

        // Load brush image if one was saved
        this->loadBrushImage(this->brushName->getListSelectedValue());

        // Attempt to restore sculpt/paint data from the binary sidecar file
        if (this->planetLoadedFromFile)
        {
            this->loadPlanetDataFromFile();
        }

        this->postInitDone = true;
        this->createPlanet();

        this->gameObjectPtr->getAttribute(GameObject::AttrDynamic())->setVisible(false);
        this->gameObjectPtr->getAttribute(GameObject::AttrCastShadows())->setVisible(false);
        this->gameObjectPtr->getAttribute(GameObject::AttrClampY())->setVisible(false);

        // Subscribe to EventDataNewComponent so we are notified the moment
        // DatablockPbsComponent finishes its own postInit(). At that point all
        // Ogre state is valid and we can safely call wireBlendTextureToPbsDatablock()
        // from the main thread via enqueueAndWait. This avoids the render-thread
        // deadlock that occurred when calling createComponent from a tracked closure.
        // The listener unsubscribes itself after the first matching event.
        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &PlanetTerraComponent::handleNewComponent), EventDataNewComponent::getStaticEventType());

        return true;
    }

    bool PlanetTerraComponent::connect(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetTerraComponent::connect] GO=" + this->gameObjectPtr->getName() +
                                                                                " nodePos=" + Ogre::StringConverter::toString(this->gameObjectPtr->getSceneNode()->_getDerivedPositionUpdated()) +
                                                                                " nodeRot=" + Ogre::StringConverter::toString(this->gameObjectPtr->getSceneNode()->_getDerivedOrientationUpdated()));

        // LOD first: sets lodTextureMode, which wireBlend applies to the datablock (UV1 for the detail maps)
        this->lodStart();

        this->wireBlendTextureToPbsDatablock();

        return true;
    }

    bool PlanetTerraComponent::disconnect(void)
    {
        // Destroys all chunks, shows the 64x64 mesh again and restores the editor UV setup
        this->lodStop();

        removeInputListener();

        // After stopping the simulation the editor restores the snapshot of all game objects. That can give the planet item its
        // datablock or its detail weight map back without the painted blend map (the planet then shows only the first layer, grey).
        // So the blend map is wired again a moment later, when the restore is done. The game object is looked up by id, because it may be gone then.
        const unsigned long planetId = this->gameObjectPtr->getId();
        NOWA::ProcessPtr delayProcess(new NOWA::DelayProcess(0.25f));
        auto rewireFunction = [planetId]()
        {
            GameObjectPtr planetGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(planetId);
            if (nullptr == planetGameObjectPtr)
            {
                return;
            }
            auto planetTerraCompPtr = NOWA::makeStrongPtr(planetGameObjectPtr->getComponent<PlanetTerraComponent>());
            if (nullptr == planetTerraCompPtr || true == planetTerraCompPtr->lodRunning)
            {
                return;
            }
            planetTerraCompPtr->wireBlendTextureToPbsDatablock();
            planetTerraCompPtr->setDetailUVScale(planetTerraCompPtr->detailUVScale->getReal());
        };
        delayProcess->attachChild(NOWA::ProcessPtr(new NOWA::ClosureProcess(rewireFunction)));
        NOWA::ProcessManager::getInstance()->attachProcess(delayProcess);
        return true;
    }

    bool PlanetTerraComponent::onCloned(void)
    {
        return true;
    }
    void PlanetTerraComponent::onAddComponent(void)
    {
    }

    void PlanetTerraComponent::onRemoveComponent(void)
    {
        this->removeInputListener();

        // Clean up all event subscriptions
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &PlanetTerraComponent::handleNewComponent), EventDataNewComponent::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &PlanetTerraComponent::handleMeshModifyMode), EventDataEditorMode::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &PlanetTerraComponent::handleGameObjectSelected), EventDataGameObjectSelected::getStaticEventType());
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &PlanetTerraComponent::handleComponentManuallyDeleted), EventDataDeleteComponent::getStaticEventType());

        if (this->rayQuery)
        {
            this->gameObjectPtr->getSceneManager()->destroyQuery(this->rayQuery);
            this->rayQuery = nullptr;
        }

        this->destroyPlanet();
    }

    void PlanetTerraComponent::onOtherComponentRemoved(unsigned int)
    {
    }
    void PlanetTerraComponent::onOtherComponentAdded(unsigned int)
    {
    }

    // =========================================================================
    //  clone
    // =========================================================================

    GameObjectCompPtr PlanetTerraComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        PlanetTerraComponentPtr cloned(boost::make_shared<PlanetTerraComponent>());
        cloned->setRadius(radius->getReal());
        cloned->setSegmentsH(segmentsH->getUInt());
        cloned->setSegmentsV(segmentsV->getUInt());
        cloned->setBlendTexSize(blendTexSize->getUInt());
        cloned->setBrushSize(brushSize->getReal());
        cloned->setBrushIntensity(brushIntensity->getReal());
        cloned->setBrushFalloff(brushFalloff->getReal());
        cloned->lodEnabled->setValue(this->lodEnabled->getBool());
        cloned->lodTargetQuadSize->setValue(this->lodTargetQuadSize->getReal());
        cloned->lodSplitFactor->setValue(this->lodSplitFactor->getReal());
        cloned->lodDetailAmplitude->setValue(this->lodDetailAmplitude->getReal());
        cloned->lodDetailWavelength->setValue(this->lodDetailWavelength->getReal());
        cloned->lodTextureTileSize->setValue(this->lodTextureTileSize->getReal());
        cloned->lodChunksPerFrame->setValue(this->lodChunksPerFrame->getUInt());
        cloned->lodTextureDetailDistance->setValue(this->lodTextureDetailDistance->getReal());
        cloned->lodCollisionDistance->setValue(this->lodCollisionDistance->getReal());
        cloned->craterDensity->setValue(this->craterDensity->getReal());
        cloned->craterMaxRadius->setValue(this->craterMaxRadius->getReal());
        cloned->craterMinRadius->setValue(this->craterMinRadius->getReal());
        cloned->craterDepth->setValue(this->craterDepth->getReal());
        cloned->craterSeed->setValue(this->craterSeed->getUInt());
        cloned->canyonCoverage->setValue(this->canyonCoverage->getReal());
        cloned->canyonScale->setValue(this->canyonScale->getReal());
        cloned->canyonWidth->setValue(this->canyonWidth->getReal());
        cloned->canyonDepth->setValue(this->canyonDepth->getReal());
        cloned->canyonTerraceSteps->setValue(this->canyonTerraceSteps->getUInt());
        cloned->canyonTerraceSharpness->setValue(this->canyonTerraceSharpness->getReal());
        cloned->mesaStepHeight->setValue(this->mesaStepHeight->getReal());
        cloned->canyonSeed->setValue(this->canyonSeed->getUInt());

        clonedGameObjectPtr->addComponent(cloned);
        cloned->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(cloned));
        return cloned;
    }

    void PlanetTerraComponent::update(Ogre::Real dt, bool notSimulating)
    {
        // Chunk quadtree: selection + CPU builds here, GPU work batched into one render command per frame.
        this->lodUpdate(dt);
    }

    bool PlanetTerraComponent::canStaticAddComponent(GameObject* gameObject)
    {
        auto thisCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<PlanetTerraComponent>());
        if (nullptr == thisCompPtr)
        {
            return true;
        }
        return false;
    }

    std::optional<NOWA::GameObjectTypeDescriptor> PlanetTerraComponent::getStaticTypeDescriptor()
    {
        NOWA::GameObjectTypeDescriptor desc;
        desc.type = eType::ITEM;
        desc.displayName = "Planet Terra";
        desc.meshToDisplay = "Node.mesh";
        desc.needsMeshItem = false;
        desc.forceZeroTransform = false;
        desc.autoComponents = {PlanetTerraComponent::getStaticClassName(), DatablockPbsComponent::getStaticClassName()};
        return desc;
    }

    void PlanetTerraComponent::writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc)
    {
        GameObjectComponent::writeXML(propertiesXML, doc);

        auto addProp = [&](const Ogre::String& propName, const Ogre::String& typeStr, const Ogre::String& valueStr)
        {
            xml_node<>* node = doc.allocate_node(node_element, "property");
            node->append_attribute(doc.allocate_attribute("type", doc.allocate_string(typeStr.c_str())));
            node->append_attribute(doc.allocate_attribute("name", doc.allocate_string(propName.c_str())));
            node->append_attribute(doc.allocate_attribute("data", doc.allocate_string(valueStr.c_str())));
            propertiesXML->append_node(node);
        };

        addProp(AttrActivated(), "12", XMLConverter::ConvertString(doc, activated->getBool()));
        addProp(AttrRadius(), "6", XMLConverter::ConvertString(doc, radius->getReal()));
        addProp(AttrSegmentsH(), "2", XMLConverter::ConvertString(doc, segmentsH->getUInt()));
        addProp(AttrSegmentsV(), "2", XMLConverter::ConvertString(doc, segmentsV->getUInt()));
        addProp(AttrBlendTexSize(), "2", XMLConverter::ConvertString(doc, blendTexSize->getUInt()));
        addProp(AttrBrushName(), "7", brushName->getListSelectedValue());
        addProp(AttrBrushSize(), "6", XMLConverter::ConvertString(doc, brushSize->getReal()));
        addProp(AttrBrushIntensity(), "6", XMLConverter::ConvertString(doc, brushIntensity->getReal()));
        addProp(AttrBrushFalloff(), "6", XMLConverter::ConvertString(doc, brushFalloff->getReal()));
        addProp(AttrDetailUVScale(), "6", XMLConverter::ConvertString(doc, detailUVScale->getReal()));
        addProp(AttrBaseUVScale(), "6", XMLConverter::ConvertString(doc, baseUVScale->getReal()));
        addProp(AttrLodEnabled(), "12", XMLConverter::ConvertString(doc, this->lodEnabled->getBool()));
        addProp(AttrLodTargetQuadSize(), "6", XMLConverter::ConvertString(doc, this->lodTargetQuadSize->getReal()));
        addProp(AttrLodSplitFactor(), "6", XMLConverter::ConvertString(doc, this->lodSplitFactor->getReal()));
        addProp(AttrLodDetailAmplitude(), "6", XMLConverter::ConvertString(doc, this->lodDetailAmplitude->getReal()));
        addProp(AttrLodDetailWavelength(), "6", XMLConverter::ConvertString(doc, this->lodDetailWavelength->getReal()));
        addProp(AttrLodTextureTileSize(), "6", XMLConverter::ConvertString(doc, this->lodTextureTileSize->getReal()));
        addProp(AttrLodChunksPerFrame(), "2", XMLConverter::ConvertString(doc, this->lodChunksPerFrame->getUInt()));
        addProp(AttrLodTextureDetailDistance(), "6", XMLConverter::ConvertString(doc, this->lodTextureDetailDistance->getReal()));
        addProp(AttrLodCollisionDistance(), "6", XMLConverter::ConvertString(doc, this->lodCollisionDistance->getReal()));
        addProp(AttrCraterDensity(), "6", XMLConverter::ConvertString(doc, this->craterDensity->getReal()));
        addProp(AttrCraterMaxRadius(), "6", XMLConverter::ConvertString(doc, this->craterMaxRadius->getReal()));
        addProp(AttrCraterMinRadius(), "6", XMLConverter::ConvertString(doc, this->craterMinRadius->getReal()));
        addProp(AttrCraterDepth(), "6", XMLConverter::ConvertString(doc, this->craterDepth->getReal()));
        addProp(AttrCraterSeed(), "2", XMLConverter::ConvertString(doc, this->craterSeed->getUInt()));
        addProp(AttrCanyonCoverage(), "6", XMLConverter::ConvertString(doc, this->canyonCoverage->getReal()));
        addProp(AttrCanyonScale(), "6", XMLConverter::ConvertString(doc, this->canyonScale->getReal()));
        addProp(AttrCanyonWidth(), "6", XMLConverter::ConvertString(doc, this->canyonWidth->getReal()));
        addProp(AttrCanyonDepth(), "6", XMLConverter::ConvertString(doc, this->canyonDepth->getReal()));
        addProp(AttrCanyonTerraceSteps(), "2", XMLConverter::ConvertString(doc, this->canyonTerraceSteps->getUInt()));
        addProp(AttrCanyonTerraceSharpness(), "6", XMLConverter::ConvertString(doc, this->canyonTerraceSharpness->getReal()));
        addProp(AttrMesaStepHeight(), "6", XMLConverter::ConvertString(doc, this->mesaStepHeight->getReal()));
        addProp(AttrCanyonSeed(), "2", XMLConverter::ConvertString(doc, this->canyonSeed->getUInt()));

        // Save the heavy geometry data to the binary sidecar
        this->savePlanetDataToFile();

        // Save blend weight data as PNG from the CPU blendData array.
        // The CPU array is always authoritative - all paint strokes write there first.
        if (nullptr != this->planet)
        {
            const Ogre::String blendFilePath = Core::getSingletonPtr()->getCurrentProjectPath() + "/" + Core::getSingletonPtr()->getSceneName() + "/" + this->planet->getBlendTextureName() + ".png";
            this->planet->saveBlendDataToFile(blendFilePath);
        }
    }

    void PlanetTerraComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (AttrActivated() == attribute->getName())
        {
            setActivated(attribute->getBool());
        }
        else if (AttrRadius() == attribute->getName())
        {
            setRadius(attribute->getReal());
        }
        else if (AttrSegmentsH() == attribute->getName())
        {
            setSegmentsH(attribute->getUInt());
        }
        else if (AttrSegmentsV() == attribute->getName())
        {
            setSegmentsV(attribute->getUInt());
        }
        else if (AttrBlendTexSize() == attribute->getName())
        {
            setBlendTexSize(attribute->getUInt());
        }
        else if (AttrEditMode() == attribute->getName())
        {
            setEditMode(attribute->getListSelectedValue());
        }
        else if (AttrBrushMode() == attribute->getName())
        {
            setBrushMode(attribute->getListSelectedValue());
        }
        else if (AttrPaintLayer() == attribute->getName())
        {
            setPaintLayer(attribute->getListSelectedValue());
        }
        else if (AttrBrushName() == attribute->getName())
        {
            setBrushName(attribute->getListSelectedValue());
        }
        else if (AttrBrushSize() == attribute->getName())
        {
            brushSize->setValue(attribute->getReal());
        }
        else if (AttrBrushIntensity() == attribute->getName())
        {
            brushIntensity->setValue(attribute->getReal());
        }
        else if (AttrBrushFalloff() == attribute->getName())
        {
            brushFalloff->setValue(attribute->getReal());
        }
        else if (AttrDetailUVScale() == attribute->getName())
        {
            this->setDetailUVScale(attribute->getReal());
        }
        else if (AttrBaseUVScale() == attribute->getName())
        {
            this->setBaseUVScale(attribute->getReal());
        }
        else if (AttrLodEnabled() == attribute->getName())
        {
            this->setLodEnabled(attribute->getBool());
        }
        else if (AttrLodTargetQuadSize() == attribute->getName())
        {
            this->setLodTargetQuadSize(attribute->getReal());
        }
        else if (AttrLodSplitFactor() == attribute->getName())
        {
            this->setLodSplitFactor(attribute->getReal());
        }
        else if (AttrLodDetailAmplitude() == attribute->getName())
        {
            this->setLodDetailAmplitude(attribute->getReal());
        }
        else if (AttrLodDetailWavelength() == attribute->getName())
        {
            this->setLodDetailWavelength(attribute->getReal());
        }
        else if (AttrLodTextureTileSize() == attribute->getName())
        {
            this->setLodTextureTileSize(attribute->getReal());
        }
        else if (AttrLodChunksPerFrame() == attribute->getName())
        {
            this->setLodChunksPerFrame(attribute->getUInt());
        }
        else if (AttrLodTextureDetailDistance() == attribute->getName())
        {
            this->setLodTextureDetailDistance(attribute->getReal());
        }
        else if (AttrLodCollisionDistance() == attribute->getName())
        {
            this->setLodCollisionDistance(attribute->getReal());
        }
        else if (AttrCraterDensity() == attribute->getName())
        {
            this->setCraterDensity(attribute->getReal());
        }
        else if (AttrCraterMaxRadius() == attribute->getName())
        {
            this->setCraterMaxRadius(attribute->getReal());
        }
        else if (AttrCraterMinRadius() == attribute->getName())
        {
            this->setCraterMinRadius(attribute->getReal());
        }
        else if (AttrCraterDepth() == attribute->getName())
        {
            this->setCraterDepth(attribute->getReal());
        }
        else if (AttrCraterSeed() == attribute->getName())
        {
            this->setCraterSeed(attribute->getUInt());
        }
        else if (AttrCanyonCoverage() == attribute->getName())
        {
            this->setCanyonCoverage(attribute->getReal());
        }
        else if (AttrCanyonScale() == attribute->getName())
        {
            this->setCanyonScale(attribute->getReal());
        }
        else if (AttrCanyonWidth() == attribute->getName())
        {
            this->setCanyonWidth(attribute->getReal());
        }
        else if (AttrCanyonDepth() == attribute->getName())
        {
            this->setCanyonDepth(attribute->getReal());
        }
        else if (AttrCanyonTerraceSteps() == attribute->getName())
        {
            this->setCanyonTerraceSteps(attribute->getUInt());
        }
        else if (AttrCanyonTerraceSharpness() == attribute->getName())
        {
            this->setCanyonTerraceSharpness(attribute->getReal());
        }
        else if (AttrMesaStepHeight() == attribute->getName())
        {
            this->setMesaStepHeight(attribute->getReal());
        }
        else if (AttrCanyonSeed() == attribute->getName())
        {
            this->setCanyonSeed(attribute->getUInt());
        }
    }

    bool PlanetTerraComponent::executeAction(const Ogre::String& actionId, NOWA::Variant* attribute)
    {
        if (ActionBakeMesh() == actionId)
        {
            return this->bakeMeshToFile();
        }
        return true;
    }

    // =========================================================================
    //  Planet lifecycle
    // =========================================================================

    void PlanetTerraComponent::createPlanet(void)
    {
        if (this->planet || !this->postInitDone)
        {
            return;
        }

        this->planet = new PlanetTerra(this->gameObjectPtr->getName(), this->gameObjectPtr->getSceneManager());

        // Apply baseUVScale before create() so UV1 is baked correctly into vertex data
        this->planet->setBaseUVScale(this->baseUVScale->getReal());

        NOWA::GraphicsModule::RenderCommand cmd = [this]()
        {
            const float r = this->radius->getReal();
            const int segH = static_cast<int>(this->segmentsH->getUInt());
            const int segV = static_cast<int>(this->segmentsV->getUInt());
            const int bts = static_cast<int>(this->blendTexSize->getUInt());

            const float lodDist = static_cast<float>(this->gameObjectPtr->getLodDistance());
            const float renderDist = static_cast<float>(this->gameObjectPtr->getRenderDistance());
            const float effectiveLodDist = (lodDist > 0.0f) ? lodDist : (renderDist > 0.0f) ? renderDist : this->radius->getReal() * 4.0f;

            // const float effectiveLodDist = 100000.0f;

            // useBlendWeight: true if 0u != this->blendTexSize->getUInt()
            if (!this->planet->create(r, segH, segV, bts, this->gameObjectPtr->getSceneNode(), PlanetTerraComponent::DefaultMaterialName(), effectiveLodDist, 0u != this->blendTexSize->getUInt()))
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetTerraComponent] Planet creation failed for: " + this->gameObjectPtr->getName());
                return;
            }

            // internally weight texture is set
            this->planet->setDatablockByName(PlanetTerraComponent::DefaultMaterialName());

            // Prevent the planet Item from being caught by the editor's rubber-band
            // selection box. The planet is picked only via our explicit ray cast in
            // mousePressed, not through the generic editor selection mechanism.
            // this->planet->getItem()->setQueryFlags(0u);

            // Restore sculpt / paint data if loaded from file
            if (false == this->loadedHeightData.empty())
            {
                this->planet->restoreHeightData(this->loadedHeightData);
                this->planet->restoreBlendData(this->loadedBlendData.empty() ? std::vector<uint8_t>() : this->loadedBlendData);
                this->loadedHeightData.clear();
                this->loadedBlendData.clear();

                this->planet->recalculateNormals();
                this->planet->recalculateTangents();
                this->planet->uploadVertexData();
                this->planet->uploadBlendData();
            }

            this->markLayerSnapshotDirty();

            this->gameObjectPtr->setDoNotDestroyMovableObject(true);
            this->gameObjectPtr->init(this->planet->getItem());
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "PlanetTerraComponent::createPlanet");

        // Rebuilt while simulating (e.g. setRadius from Lua): the LOD runs again on the new heights
        if (true == this->bConnected)
        {
            this->lodStart();
        }
    }

    void PlanetTerraComponent::destroyPlanet(void)
    {
        if (nullptr == this->planet)
        {
            return;
        }

        // Chunks hang at the planet node and use the planet item's datablock: remove them first.
        this->lodStop();

        // Tell DatablockPbsComponent to re-clone on next postInit.
        // destroyPlanet() creates a new Item in createPlanet(), which starts with
        // the original template datablock. If alreadyCloned stays true,
        // preReadDatablock() reads the template instead of the clone and
        // wireBlendTextureToPbsDatablockInternal modifies the shared template,
        // corrupting all planets that share it.
        auto datablockComp = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<DatablockPbsComponent>());
        if (nullptr != datablockComp)
        {
            datablockComp->forceReclone();
        }

        auto* p = this->planet;
        planet = nullptr;
        this->markLayerSnapshotDirty();

        NOWA::GraphicsModule::RenderCommand cmd = [p, this]()
        {
            p->destroy();
            delete p;
            this->gameObjectPtr->nullMovableObject();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "PlanetTerraComponent::destroyPlanet");
    }

    // =========================================================================
    //  Input listener registration (render thread required by NOWA InputDeviceCore)
    // =========================================================================

    void PlanetTerraComponent::addInputListener(void)
    {
        const Ogre::String id = getStaticClassName() + "_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());
        if (auto* core = InputDeviceCore::getSingletonPtr())
        {
            core->addKeyListener(this, id);
            core->addMouseListener(this, id);
        }
    }

    void PlanetTerraComponent::removeInputListener(void)
    {
        const Ogre::String id = getStaticClassName() + "_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());
        if (auto* core = InputDeviceCore::getSingletonPtr())
        {
            core->removeKeyListener(id);
            core->removeMouseListener(id);
        }
    }

    // =========================================================================
    //  OIS key handlers
    // =========================================================================

    bool PlanetTerraComponent::keyPressed(const OIS::KeyEvent& evt)
    {
        if (!activated->getBool())
        {
            return true;
        }
        if (evt.key == OIS::KC_LSHIFT || evt.key == OIS::KC_RSHIFT)
        {
            isShiftPressed = true;
        }
        return true;
    }

    bool PlanetTerraComponent::keyReleased(const OIS::KeyEvent& evt)
    {
        if (evt.key == OIS::KC_LSHIFT || evt.key == OIS::KC_RSHIFT)
        {
            isShiftPressed = false;
        }
        return true;
    }

    // =========================================================================
    //  OIS mouse handlers
    // =========================================================================

    bool PlanetTerraComponent::mousePressed(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
    {
        if (!activated->getBool() || !isEditorMeshModifyMode || !isSelected)
        {
            return true;
        }
        if (id != OIS::MB_Left)
        {
            return true;
        }
        if (NOWA::GraphicsModule::getInstance()->getMyGUIFocusWidget())
        {
            return true;
        }
        if (!this->planet)
        {
            return true;
        }

        Ogre::Camera* cam = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
        if (!cam)
        {
            return true;
        }

        // Build the ray from screen coordinates
        const float screenX = static_cast<float>(evt.state.X.abs) / static_cast<float>(evt.state.width);
        const float screenY = static_cast<float>(evt.state.Y.abs) / static_cast<float>(evt.state.height);
        const Ogre::Ray worldRay = cam->getCameraToViewportRay(screenX, screenY);

        // Direct triangle raycast against the planet mesh CPU data.
        // The planet item has queryFlags=0 to avoid editor selection rectangle —
        // so we cannot use the scene query system here.
        Ogre::Vector3 hitPos = Ogre::Vector3::ZERO;
        Ogre::Vector3 hitNorm = Ogre::Vector3::UNIT_Y;
        bool hit = false;
        float bestDist = std::numeric_limits<float>::max();

        const Ogre::Matrix4 nodeInv = this->gameObjectPtr->getSceneNode()->_getFullTransform().inverse();
        Ogre::Matrix3 nodeInv3;
        nodeInv.extract3x3Matrix(nodeInv3);

        const Ogre::Ray localRay(nodeInv * worldRay.getOrigin(), (nodeInv3 * worldRay.getDirection()).normalisedCopy());

        const std::vector<Ogre::Vector3>& verts = this->planet->getVertices();
        const std::vector<Ogre::uint32>& idxs = this->planet->getIndices();
        const size_t idxCount = this->planet->getIndexCount();

        for (size_t i = 0u; i < idxCount; i += 3u)
        {
            const Ogre::Vector3& v0 = verts[idxs[i]];
            const Ogre::Vector3& v1 = verts[idxs[i + 1]];
            const Ogre::Vector3& v2 = verts[idxs[i + 2]];

            std::pair<bool, Ogre::Real> r = Ogre::Math::intersects(localRay, v0, v1, v2, true, false);
            if (r.first && r.second < bestDist)
            {
                bestDist = r.second;
                hitPos = this->gameObjectPtr->getSceneNode()->_getFullTransform() * localRay.getPoint(r.second);
                Ogre::Vector3 fn = (v1 - v0).crossProduct(v2 - v0).normalisedCopy();
                hitNorm = (nodeInv3.Transpose() * fn).normalisedCopy();
                hit = true;
            }
        }

        if (hit)
        {
            this->isPressing = true;
            this->brushStrokeActive = false;
            this->brushStrokePreEditData = this->getPlanetData();

            if (this->editMode->getListSelectedValue() == "Sculpt")
            {
                this->doApplySculptBrush(hitPos, hitNorm);
            }
            else
            {
                // Compute equirectangular UV matching the sphere vertex UV generation exactly.
                // Sphere vertex UV: u = h/segH = theta/(2PI) where theta goes 0..2PI.
                // atan2 gives angle in (-PI, PI] so we wrap negatives to get 0..1.
                const Ogre::Vector3 localHit = nodeInv * hitPos;
                const Ogre::Vector3 dir = localHit.normalisedCopy();

                float u = std::atan2(dir.z, dir.x) / (2.0f * Ogre::Math::PI);
                if (u < 0.0f)
                {
                    u += 1.0f;
                }
                // v: phi = acos(dir.y), v = phi/PI. Same as 0.5 - asin(dir.y)/PI.
                const float v = 0.5f - std::asin(Ogre::Math::Clamp(dir.y, -1.0f, 1.0f)) / Ogre::Math::PI;

                this->doApplyPaintBrush(Ogre::Vector2(u, v));
            }
        }
        else
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlanetTerraComponent] mousePressed: no triangle hit on planet '" + this->gameObjectPtr->getName() + "'.");
        }

        return false;
    }

    bool PlanetTerraComponent::mouseMoved(const OIS::MouseEvent& evt)
    {
        if (!this->activated->getBool() || !this->isEditorMeshModifyMode || !this->isSelected)
        {
            return true;
        }
        if (!this->isPressing || !this->planet)
        {
            return true;
        }
        if (NOWA::GraphicsModule::getInstance()->getMyGUIFocusWidget())
        {
            return true;
        }

        Ogre::Camera* cam = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
        if (!cam)
        {
            return true;
        }

        const float screenX = static_cast<float>(evt.state.X.abs) / static_cast<float>(evt.state.width);
        const float screenY = static_cast<float>(evt.state.Y.abs) / static_cast<float>(evt.state.height);
        const Ogre::Ray worldRay = cam->getCameraToViewportRay(screenX, screenY);

        const Ogre::Matrix4 nodeInv = this->gameObjectPtr->getSceneNode()->_getFullTransform().inverse();
        Ogre::Matrix3 nodeInv3;
        nodeInv.extract3x3Matrix(nodeInv3);

        const Ogre::Ray localRay(nodeInv * worldRay.getOrigin(), (nodeInv3 * worldRay.getDirection()).normalisedCopy());

        const std::vector<Ogre::Vector3>& verts = this->planet->getVertices();
        const std::vector<Ogre::uint32>& idxs = this->planet->getIndices();
        const size_t idxCount = this->planet->getIndexCount();

        Ogre::Vector3 hitPos = Ogre::Vector3::ZERO;
        Ogre::Vector3 hitNorm = Ogre::Vector3::UNIT_Y;
        float bestDist = std::numeric_limits<float>::max();
        bool hit = false;

        for (size_t i = 0u; i < idxCount; i += 3u)
        {
            std::pair<bool, Ogre::Real> r = Ogre::Math::intersects(localRay, verts[idxs[i]], verts[idxs[i + 1]], verts[idxs[i + 2]], true, false);
            if (r.first && r.second < bestDist)
            {
                bestDist = r.second;
                hitPos = this->gameObjectPtr->getSceneNode()->_getFullTransform() * localRay.getPoint(r.second);
                Ogre::Vector3 fn = (verts[idxs[i + 1]] - verts[idxs[i]]).crossProduct(verts[idxs[i + 2]] - verts[idxs[i]]).normalisedCopy();
                hitNorm = (nodeInv3.Transpose() * fn).normalisedCopy();
                hit = true;
            }
        }

        if (hit)
        {
            if (this->editMode->getListSelectedValue() == "Sculpt")
            {
                this->doApplySculptBrush(hitPos, hitNorm);
            }
            else
            {
                const Ogre::Vector3 localHit = nodeInv * hitPos;
                const Ogre::Vector3 dir = localHit.normalisedCopy();

                float u = std::atan2(dir.z, dir.x) / (2.0f * Ogre::Math::PI);
                if (u < 0.0f)
                {
                    u += 1.0f;
                }
                const float v = 0.5f - std::asin(Ogre::Math::Clamp(dir.y, -1.0f, 1.0f)) / Ogre::Math::PI;

                this->doApplyPaintBrush(Ogre::Vector2(u, v));
            }
        }

        return false;
    }

    bool PlanetTerraComponent::mouseReleased(const OIS::MouseEvent&, OIS::MouseButtonID id)
    {
        if (id != OIS::MB_Left)
        {
            return true;
        }

        if (this->isPressing && this->brushStrokeActive)
        {
            this->fireUndoEvent(this->brushStrokePreEditData);
            // Painted layers changed: city and foliage queries read them again
            this->markLayerSnapshotDirty();
        }

        this->isPressing = false;
        this->brushStrokeActive = false;
        return false;
    }

    void PlanetTerraComponent::doApplySculptBrush(const Ogre::Vector3& worldHitPos, const Ogre::Vector3& /*worldHitNorm*/)
    {
        // Transform hit to planet local space
        const Ogre::Matrix4 inv = this->gameObjectPtr->getSceneNode()->_getFullTransform().inverse();
        const Ogre::Vector3 localHit = inv * worldHitPos;

        // invert = Shift held (dig instead of raise for Pull mode, etc.)
        const bool invert = isShiftPressed;

        // CPU sculpt (main thread)
        planet->applyBrush(localHit, invert, getBrushModeEnum(), brushData, brushImageW, brushImageH, brushSize->getReal(), brushIntensity->getReal(), brushFalloff->getReal());

        planet->recalculateNormals();
        planet->recalculateTangents();

        // Upload to GPU (render thread)
        NOWA::GraphicsModule::RenderCommand cmd = [this]()
        {
            planet->uploadVertexData();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "PlanetTerraComponent::sculptUpload");

        this->brushStrokeActive = true;
        this->hasModifiedData = true;
    }

    void PlanetTerraComponent::doApplyPaintBrush(const Ogre::Vector2& hitUV)
    {
        const bool invert = this->isShiftPressed;

        /*Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlanetTerraComponent] Paint UV=(" + Ogre::StringConverter::toString(hitUV.x) + ", " + Ogre::StringConverter::toString(hitUV.y) +
                                                                               ") layer=" + Ogre::StringConverter::toString(this->getPaintLayerId()) + " brushSize=" + Ogre::StringConverter::toString(this->brushSize->getReal()) +
                                                                               " blendTexSize=" + Ogre::StringConverter::toString(this->blendTexSize->getUInt()) +
                                                                               " blendDataSize=" + Ogre::StringConverter::toString(static_cast<unsigned int>(this->planet->getBlendDataCopy().size())));*/

        this->planet->applyPaintBrush(hitUV, invert, this->getPaintLayerId(), this->brushData, this->brushImageW, this->brushImageH, this->brushSize->getReal(), this->brushIntensity->getReal(), this->brushFalloff->getReal());

        NOWA::GraphicsModule::RenderCommand cmd = [this]()
        {
            this->planet->uploadBlendData();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "PlanetTerraComponent::paintUpload");

        this->brushStrokeActive = true;
        this->hasModifiedData = true;
    }

    void PlanetTerraComponent::updateModificationState(void)
    {
        const bool shouldBeActive = activated->getBool() && isEditorMeshModifyMode && isSelected && this->isEditFocusOwner();

        if (shouldBeActive)
        {
            addInputListener();
        }
        else
        {
            removeInputListener();
            isPressing = false;
            brushStrokeActive = false;
        }
    }

    bool PlanetTerraComponent::bakeMeshToFile(void)
    {
        if (!planet || !planet->getMesh())
        {
            return false;
        }

        const Ogre::String meshFileName = this->gameObjectPtr->getName() + "_Planet.mesh";
        const Ogre::String filePath = Core::getSingletonPtr()->getCurrentProjectPath() + "/" + Core::getSingletonPtr()->getSceneName() + "/" + meshFileName;

        bool success = false;
        NOWA::GraphicsModule::RenderCommand cmd = [this, filePath, &success]()
        {
            try
            {
                Ogre::MeshSerializer serializer(Ogre::Root::getSingletonPtr()->getRenderSystem()->getVaoManager());
                serializer.exportMesh(planet->getMesh().get(), filePath, Ogre::MESH_VERSION_LATEST, Ogre::Serializer::ENDIAN_NATIVE);
                success = true;
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlanetTerraComponent] Baked mesh to: " + filePath);
            }
            catch (Ogre::Exception& e)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetTerraComponent] Bake failed: " + e.getDescription());
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "PlanetTerraComponent::bakeMesh");

        if (success)
        {
            // Refresh mesh resource list so it shows up in the editor immediately
            boost::shared_ptr<EventDataRefreshMeshResources> evt(new EventDataRefreshMeshResources());
            AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(evt);
        }

        return success;
    }

    void PlanetTerraComponent::wireBlendTextureToPbsDatablockInternal(void)
    {
        if (!this->planet || !this->planet->getBlendTex())
        {
            return;
        }

        auto datablockComp = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<DatablockPbsComponent>());
        if (!datablockComp)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetTerraComponent] wireBlend: no DatablockPbsComponent on '" + this->gameObjectPtr->getName() + "'.");
            return;
        }

        Ogre::HlmsPbsDatablock* pbsDb = datablockComp->getDataBlock();
        if (!pbsDb)
        {
            return;
        }

        // Guard: never modify the shared template datablock.
        // If alreadyCloned was not properly set after a destroyPlanet/createPlanet
        // cycle, getDataBlock() returns the template PlanetTerraDefaultMaterial.
        // Writing the blend texture into the template corrupts all planets that
        // share it. Detect this by checking whether the datablock name contains
        // the NOWA clone suffix "__". If it does not, it is still the template.
        const Ogre::String* dbName = pbsDb->getNameStr();
        if (nullptr == dbName || dbName->find("__") == Ogre::String::npos)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                "[PlanetTerraComponent] wireBlend: datablock '" + (dbName ? *dbName : "null") + "' for '" + this->gameObjectPtr->getName() + "' is not a clone -- skipping to avoid corrupting shared template.");
            return;
        }

        if (0u != this->blendTexSize->getUInt())
        {
            // While the LOD chunks are shown, they read the cube face atlas (their UV0 points into it)
            Ogre::TextureGpu* weightTex = (true == this->lodAtlasBound && nullptr != this->lodAtlasTex) ? this->lodAtlasTex : this->planet->getBlendTex();
            datablockComp->setTextureDirectly(Ogre::PBSM_DETAIL_WEIGHT, weightTex);
        }

        this->planet->getItem()->getSubItem(0)->setDatablock(pbsDb);

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
            "[wireBlend] GO=" + this->gameObjectPtr->getName() + " blendTexSize=" + Ogre::StringConverter::toString(this->blendTexSize->getUInt()) + " baseUVScale=" + Ogre::StringConverter::toString(this->planet->getBaseUVScale()) +
                " diffuseUVsrc_before=" + Ogre::StringConverter::toString(pbsDb->getTextureUvSource(Ogre::PBSM_DIFFUSE)) + " normalUVsrc_before=" + Ogre::StringConverter::toString(pbsDb->getTextureUvSource(Ogre::PBSM_NORMAL)) +
                " nodePos=" + Ogre::StringConverter::toString(this->gameObjectPtr->getSceneNode()->_getDerivedPositionUpdated()) + " nodeRot=" + Ogre::StringConverter::toString(this->gameObjectPtr->getSceneNode()->_getDerivedOrientationUpdated()));

        pbsDb->setTextureUvSource(Ogre::PBSM_DIFFUSE, 1u);
        pbsDb->setTextureUvSource(Ogre::PBSM_NORMAL, 1u);

        // Detail maps: UV1 in LOD tiles while the LOD runs, UV0 * Detail UV Scale otherwise
        this->lodApplyTextureSetupInternal(pbsDb);

        // LOD chunks use the same (cloned) datablock as the planet item
        for (const LodChunkGpuPtr& gpu : this->lodRenderChunks)
        {
            if (nullptr != gpu->item && gpu->item->getNumSubItems() > 0)
            {
                gpu->item->getSubItem(0)->setDatablock(pbsDb);
            }
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlanetTerraComponent] Blend texture wired + UV1 assigned for '" + this->gameObjectPtr->getName() + "' datablock='" + *dbName + "'.");
    }

    void PlanetTerraComponent::wireBlendTextureToPbsDatablock(void)
    {
        if (!this->planet)
        {
            return;
        }

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->wireBlendTextureToPbsDatablockInternal();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PlanetTerraComponent::wireBlendTextureToPbsDatablock");
    }

    Ogre::String PlanetTerraComponent::getPlanetDataFilePath() const
    {
        return Core::getSingletonPtr()->getCurrentProjectPath() + "/" + Core::getSingletonPtr()->getSceneName() + "/" + this->gameObjectPtr->getName() + "_PlanetTerra_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + ".ptd";
    }

    void PlanetTerraComponent::savePlanetDataToFile()
    {
        if (!this->planet)
        {
            return;
        }

        // Only persist data that was actually modified or previously loaded.
        // Fresh flat procedural planets (never sculpted/painted) produce no useful
        // sidecar -- skipping keeps the scene folder clean, especially when
        // UniversumComponent generates dozens of planets.
        /*if (false == this->hasModifiedData)
        {
            return;
        }*/

        const std::vector<float>& heights = this->planet->getHeightDataCopy();
        const std::vector<uint8_t>& blend = this->planet->getBlendDataCopy();

        if (heights.empty())
        {
            return;
        }

        std::ofstream out(this->getPlanetDataFilePath(), std::ios::binary | std::ios::trunc);
        if (!out.good())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetTerraComponent] Cannot write planet data to: " + this->getPlanetDataFilePath());
            return;
        }

        // Header
        const char magic[4] = {'P', 'L', 'N', 'T'};
        const uint32_t version = 1u;
        const uint32_t vc = static_cast<uint32_t>(heights.size());
        const uint32_t bts = static_cast<uint32_t>(planet->getBlendTexSize());

        out.write(magic, 4);
        out.write(reinterpret_cast<const char*>(&version), 4);
        out.write(reinterpret_cast<const char*>(&vc), 4);
        out.write(reinterpret_cast<const char*>(&bts), 4);
        out.write(reinterpret_cast<const char*>(heights.data()), vc * sizeof(float));
        out.write(reinterpret_cast<const char*>(blend.data()), blend.size());

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlanetTerraComponent] Saved planet data (" + Ogre::StringConverter::toString(vc) + " verts) to: " + getPlanetDataFilePath());
    }

    bool PlanetTerraComponent::loadPlanetDataFromFile()
    {
        const Ogre::String path = getPlanetDataFilePath();
        std::ifstream in(path, std::ios::binary);
        if (!in.good())
        {
            return false;
        }

        char magic[4];
        in.read(magic, 4);
        if (magic[0] != 'P' || magic[1] != 'L' || magic[2] != 'N' || magic[3] != 'T')
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetTerraComponent] Bad magic in: " + path);
            return false;
        }

        uint32_t version = 0u, vc = 0u, bts = 0u;
        in.read(reinterpret_cast<char*>(&version), 4);
        in.read(reinterpret_cast<char*>(&vc), 4);
        in.read(reinterpret_cast<char*>(&bts), 4);

        loadedHeightData.resize(vc);
        in.read(reinterpret_cast<char*>(loadedHeightData.data()), vc * sizeof(float));

        const size_t blendBytes = static_cast<size_t>(bts) * bts * 4u;
        loadedBlendData.resize(blendBytes);
        in.read(reinterpret_cast<char*>(loadedBlendData.data()), blendBytes);

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlanetTerraComponent] Loaded planet data (" + Ogre::StringConverter::toString(vc) + " verts) from: " + path);

        const bool success = in.good() || in.eof();
        if (true == success)
        {
            // Mark dirty so the next scene save re-persists the loaded data.
            this->hasModifiedData = true;
        }
        return success;
    }

    void PlanetTerraComponent::deletePlanetDataFile()
    {
        const std::filesystem::path p(getPlanetDataFilePath());
        std::error_code ec;
        std::filesystem::remove(p, ec);
        if (!ec)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlanetTerraComponent] Deleted planet data file: " + getPlanetDataFilePath());
        }
    }

    std::vector<unsigned char> PlanetTerraComponent::getPlanetData() const
    {
        if (!planet)
        {
            return {};
        }

        const std::vector<float>& heights = planet->getHeightDataCopy();
        const std::vector<uint8_t>& blend = planet->getBlendDataCopy();

        const uint32_t vc = static_cast<uint32_t>(heights.size());
        const uint32_t bsz = static_cast<uint32_t>(blend.size());

        std::vector<unsigned char> buf;
        buf.resize(8u + vc * sizeof(float) + bsz);

        size_t off = 0u;
        memcpy(&buf[off], &vc, 4);
        off += 4u;
        memcpy(&buf[off], &bsz, 4);
        off += 4u;
        memcpy(&buf[off], heights.data(), vc * sizeof(float));
        off += vc * sizeof(float);
        memcpy(&buf[off], blend.data(), bsz);

        return buf;
    }

    void PlanetTerraComponent::setPlanetData(const std::vector<unsigned char>& data)
    {
        if (!this->planet || data.size() < 8u)
        {
            return;
        }

        uint32_t vc = 0u, bsz = 0u;
        size_t off = 0u;
        memcpy(&vc, &data[off], 4);
        off += 4u;
        memcpy(&bsz, &data[off], 4);
        off += 4u;

        const size_t expectedSize = 8u + vc * sizeof(float) + bsz;
        if (data.size() < expectedSize)
        {
            return;
        }

        std::vector<float> heights(vc);
        std::vector<uint8_t> blend(bsz);
        memcpy(heights.data(), &data[off], vc * sizeof(float));
        off += vc * sizeof(float);
        memcpy(blend.data(), &data[off], bsz);

        this->planet->restoreHeightData(heights);
        this->planet->restoreBlendData(blend);
        this->markLayerSnapshotDirty();

        NOWA::GraphicsModule::RenderCommand cmd = [this]()
        {
            this->planet->uploadVertexData();
            this->planet->uploadBlendData();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "PlanetTerraComponent::setPlanetData");

        // E.g. ProceduralPlanetComponent::generateProceduralPlanet while simulating: rebuild all chunks
        this->lodInvalidateAll();
    }

    void PlanetTerraComponent::setDynamic(bool dynamic)
    {
        if (nullptr != this->planet)
        {
            this->planet->setDynamic(dynamic);
        }
    }

    Ogre::Real PlanetTerraComponent::getComputedMaxRadius() const
    {
        if (nullptr != this->planet)
        {
            return this->planet->getComputedMaxRadius();
        }
        return this->radius->getReal(); // fallback to base radius if terra not yet built
    }

    bool PlanetTerraComponent::findFlatLandingVertex(const Ogre::Vector3& outwardDirWorld, float searchHalfAngleDeg, Ogre::Vector3& outWorldPos, Ogre::Vector3& outWorldNormal) const
    {
        if (nullptr == this->planet)
        {
            return false;
        }
        Ogre::Vector3 localPos, localNormal;
        if (false == this->planet->findFlatLandingVertex(outwardDirWorld, searchHalfAngleDeg, localPos, localNormal))
        {
            return false;
        }
        // PlanetTerra vertices are in local space (planet centre = origin, no rotation applied).
        // The planet GO's scene node has world position but negligible rotation for landing purposes.
        // Add the GO world position to convert to world space.
        const Ogre::Vector3 planetWorldPos = this->gameObjectPtr->getPosition();
        outWorldPos = planetWorldPos + localPos;
        outWorldNormal = localNormal; // direction is rotation-invariant for a sphere
        return true;
    }

    bool PlanetTerraComponent::collectSurfaceSamples(float slopeMaxDeg, float heightMinLocal, float heightMaxLocal, std::vector<PlanetTerra::SurfaceSample>& outSamples, Ogre::Vector3& outWorldOffset) const
    {
        if (nullptr == this->planet)
        {
            return false;
        }
        outWorldOffset = this->gameObjectPtr->getPosition();
        this->planet->collectSurfaceSamples(slopeMaxDeg, heightMinLocal, heightMaxLocal, outSamples);
        return true;
    }

    bool PlanetTerraComponent::collectSurfaceSamplesInCone(const Ogre::Vector3& capDirWorld, float capHalfAngleDeg, float slopeMaxDeg, float heightMinLocal, float heightMaxLocal, std::vector<PlanetTerra::SurfaceSample>& outSamples,
        Ogre::Vector3& outWorldOffset) const
    {
        if (nullptr == this->planet)
        {
            return false;
        }
        outWorldOffset = this->gameObjectPtr->getPosition();
        // capDir is already world-space and equals local-space because the planet has
        // no rotation baked in (only position differs from local to world).
        this->planet->collectSurfaceSamplesInCone(capDirWorld, capHalfAngleDeg, slopeMaxDeg, heightMinLocal, heightMaxLocal, outSamples);
        return true;
    }

    bool PlanetTerraComponent::sampleHeightAndNormalAtDirection(const Ogre::Vector3& dirWorld, Ogre::Vector3& outWorldPos, Ogre::Vector3& outWorldNormal) const
    {
        if (nullptr == this->planet)
        {
            return false;
        }
        // While the chunk LOD runs: the visible (and, near the camera, colliding) LOD surface,
        // so landing gradient and height match what the ship actually touches.
        if (true == this->isLodActive())
        {
            const Ogre::Quaternion orientation = this->gameObjectPtr->getOrientation();
            Ogre::Vector3 lodLocalPos, lodLocalNormal;
            if (true == this->sampleSurfaceLocal(orientation.Inverse() * dirWorld, lodLocalPos, lodLocalNormal))
            {
                outWorldPos = this->gameObjectPtr->getPosition() + orientation * (lodLocalPos * this->gameObjectPtr->getScale());
                outWorldNormal = orientation * lodLocalNormal;
                return true;
            }
        }
        Ogre::Vector3 localPos, localNormal;
        if (false == this->planet->sampleHeightAndNormalAtDirection(dirWorld, localPos, localNormal))
        {
            return false;
        }
        // PlanetTerra vertices are in local space (planet centre = origin, no
        // rotation applied) -- same convention as findFlatLandingVertex and
        // collectSurfaceSamples.
        const Ogre::Vector3 planetWorldPos = this->gameObjectPtr->getPosition();
        outWorldPos = planetWorldPos + localPos;
        outWorldNormal = localNormal; // direction is rotation-invariant for a sphere
        return true;
    }

    size_t PlanetTerraComponent::getVertexCount(void) const
    {
        if (nullptr == this->planet)
        {
            return 0;
        }
        return this->planet->getVertexCount();
    }

    void PlanetTerraComponent::fireUndoEvent(const std::vector<unsigned char>& oldData)
    {
        const std::vector<unsigned char> newData = this->getPlanetData();

        // Queue the full undo transaction. The EditorManager is the sole listener
        // for EventDataPlanetTerraModifyEnd — it stores old/new on its undo stack
        // and calls setPlanetData() directly when Ctrl+Z / Ctrl+Y is invoked.
        // We do NOT subscribe to this event ourselves; no ignore-flag is needed.
        boost::shared_ptr<NOWA::EventDataCommandTransactionBegin> evtBegin(new NOWA::EventDataCommandTransactionBegin("Planet Terra Edit"));
        AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(evtBegin);

        boost::shared_ptr<EventDataPlanetTerraModifyEnd> evtMod(new EventDataPlanetTerraModifyEnd(oldData, newData, this->gameObjectPtr->getId()));
        AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(evtMod);

        boost::shared_ptr<NOWA::EventDataCommandTransactionEnd> evtEnd(new NOWA::EventDataCommandTransactionEnd());
        AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(evtEnd);
    }

    void PlanetTerraComponent::loadBrushImage(const Ogre::String& name)
    {
        brushData.clear();
        brushImageW = 0;
        brushImageH = 0;

        if (name.empty() || name == "Default (Smooth)")
        {
            return;
        }

        try
        {
            Ogre::Image2 img;
            img.load(name, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);
            brushImageW = static_cast<int>(img.getWidth());
            brushImageH = static_cast<int>(img.getHeight());
            brushData.resize(static_cast<size_t>(brushImageW) * brushImageH, 0.0f);
            for (Ogre::uint32 y = 0u; y < static_cast<Ogre::uint32>(brushImageH); ++y)
            {
                for (Ogre::uint32 x = 0u; x < static_cast<Ogre::uint32>(brushImageW); ++x)
                {
                    brushData[static_cast<size_t>(y) * brushImageW + x] = img.getColourAt(x, y, 0u).r;
                }
            }
        }
        catch (Ogre::Exception& e)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetTerraComponent] Brush load failed '" + name + "': " + e.getDescription());
        }
    }

    PlanetTerra::BrushMode PlanetTerraComponent::getBrushModeEnum() const
    {
        const Ogre::String& m = brushMode->getListSelectedValue();
        if (m == "Push")
        {
            return PlanetTerra::BrushMode::PUSH;
        }
        if (m == "Smooth")
        {
            return PlanetTerra::BrushMode::SMOOTH;
        }
        if (m == "Flatten")
        {
            return PlanetTerra::BrushMode::FLATTEN;
        }
        if (m == "Inflate")
        {
            return PlanetTerra::BrushMode::INFLATE;
        }
        return PlanetTerra::BrushMode::PULL; // default
    }

    bool PlanetTerraComponent::isEditFocusOwner(void) const
    {
        if (true == this->editFocusOwner.empty())
        {
            return true;
        }
        return this->editFocusOwner == PlanetTerraComponent::getStaticClassName();
    }

    void PlanetTerraComponent::handleMeshModifyMode(NOWA::EventDataPtr eventData)
    {
        auto castEventData = boost::static_pointer_cast<EventDataEditorMode>(eventData);

        this->isEditorMeshModifyMode = (castEventData->getManipulationMode() == EditorManager::EDITOR_MESH_MODIFY_MODE);

        if (true == castEventData->hasEditFocusClaim() && castEventData->getGameObjectId() == this->gameObjectPtr->getId())
        {
            this->editFocusOwner = castEventData->getComponentClassName();
        }

        updateModificationState();
    }

    void PlanetTerraComponent::handleGameObjectSelected(NOWA::EventDataPtr eventData)
    {
        auto castData = boost::static_pointer_cast<EventDataGameObjectSelected>(eventData);

        if (castData->getGameObjectId() == this->gameObjectPtr->getId())
        {
            this->isSelected = castData->getIsSelected();
        }
        else if (castData->getIsSelected())
        {
            // Another object was selected, deselect this one
            this->isSelected = false;
        }

        // Do NOT queue EventDataEditorMode here. Forcing EDITOR_MESH_MODIFY_MODE on
        // selection hijacks the editor mouse handling and causes selection rectangles
        // to appear. The user switches edit mode via the editor toolbar.
        this->updateModificationState();
    }

    void PlanetTerraComponent::handleNewComponent(NOWA::EventDataPtr eventData)
    {
        auto castData = boost::static_pointer_cast<EventDataNewComponent>(eventData);

        // Only react when DatablockPbsComponent on THIS game object finishes postInit.
        if (castData->getGameObjectId() != this->gameObjectPtr->getId())
        {
            return;
        }
        if (castData->getComponentName() != DatablockPbsComponent::getStaticClassName())
        {
            return;
        }

        this->wireBlendTextureToPbsDatablock();

        // Apply the stored UV scale to all detail layers immediately after wiring.
        // This ensures the scale is correct on both fresh placement and scene reload.
        this->setDetailUVScale(this->detailUVScale->getReal());

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlanetTerraComponent] handleNewComponent: DatablockPbsComponent ready, blend texture wired for '" + this->gameObjectPtr->getName() + "'.");
    }

    void PlanetTerraComponent::handleComponentManuallyDeleted(NOWA::EventDataPtr eventData)
    {
        auto castData = boost::static_pointer_cast<EventDataDeleteComponent>(eventData);
        if (castData->getGameObjectId() == this->gameObjectPtr->getId() && castData->getComponentName() == this->getClassName())
        {
            deletePlanetDataFile();
        }
    }

    void PlanetTerraComponent::setActivated(bool v)
    {
        activated->setValue(v);
        updateModificationState();
    }

    bool PlanetTerraComponent::isActivated() const
    {
        return activated->getBool();
    }

    void PlanetTerraComponent::setRadius(Ogre::Real radius)
    {
        this->radius->setValue(radius);
        destroyPlanet();
        createPlanet();
        // Re-wire the new blend texture and NM textures after rebuild.
        // Without this call, the recreated planet uses the original material's
        // static weight map (PlanetTerraBlendDefault.png) which may have A=255
        // causing mntn_black to render at full weight everywhere.
        this->wireBlendTextureToPbsDatablock();
    }

    Ogre::Real PlanetTerraComponent::getRadius() const
    {
        return radius->getReal();
    }

    const std::vector<Ogre::Vector2>& PlanetTerraComponent::getUvCoords(void) const
    {
        if (nullptr != this->planet)
        {
            return this->planet->getUvCoords();
        }

        // The warning is correct — returning a reference to a temporary that gets destroyed immediately.Fix it with a static empty vector
        // static means it lives for the duration of the program, so the reference is always valid.
        static const std::vector<Ogre::Vector2> empty;
        return empty;
    }

    std::tuple<bool, Ogre::Vector3, Ogre::Vector3, Ogre::Real> PlanetTerraComponent::checkRayIntersect(const Ogre::Ray& ray, const Ogre::Vector3& position, const Ogre::Quaternion& orientation, const Ogre::Vector3& scale) const
    {
        if (nullptr == this->planet)
        {
            return std::make_tuple(false, Ogre::Vector3::ZERO, Ogre::Vector3::UNIT_Y, static_cast<Ogre::Real>(-1.0f));
        }

        // While the chunk LOD runs, rays (landing raycast, ground checks, picking) hit the visible LOD surface,
        // not the hidden 64x64 mesh. Every chunk item of this planet forwards here, so the same ray is
        // asked several times in a row -> one cached result.
        if (true == this->isLodActive())
        {
            // The cache is only used on the logic thread (editor picking can run on the render thread)
            const bool useCache = false == NOWA::GraphicsModule::getInstance()->isRenderThread();
            if (true == useCache && true == this->lodRayCacheValid && this->lodRayCacheHeightVersion == this->lodHeightVersion && ray.getOrigin() == this->lodRayCacheOrigin && ray.getDirection() == this->lodRayCacheDirection &&
                position == this->lodRayCachePosition && orientation == this->lodRayCacheOrientation && scale == this->lodRayCacheScale)
            {
                return this->lodRayCacheResult;
            }

            std::tuple<bool, Ogre::Vector3, Ogre::Vector3, Ogre::Real> result = std::make_tuple(false, Ogre::Vector3::ZERO, Ogre::Vector3::UNIT_Y, static_cast<Ogre::Real>(-1.0f));

            const Ogre::Quaternion inverseOrientation = orientation.Inverse();
            const Ogre::Vector3 localOrigin = (inverseOrientation * (ray.getOrigin() - position)) / scale;
            Ogre::Vector3 localDirection = (inverseOrientation * ray.getDirection()) / scale;
            if (localDirection.normalise() > 1e-12f)
            {
                Ogre::Real t = 0.0f;
                if (true == this->lodRayIntersectLocal(localOrigin, localDirection, t))
                {
                    const Ogre::Vector3 localHit = localOrigin + localDirection * t;
                    Ogre::Vector3 surfacePos, surfaceNormal;
                    if (false == this->sampleSurfaceLocal(localHit, surfacePos, surfaceNormal))
                    {
                        surfaceNormal = localHit.normalisedCopy();
                    }
                    const Ogre::Vector3 worldHit = position + orientation * (localHit * scale);
                    result = std::make_tuple(true, worldHit, orientation * surfaceNormal, static_cast<Ogre::Real>(worldHit.distance(ray.getOrigin())));
                }
            }

            if (false == useCache)
            {
                return result;
            }
            this->lodRayCacheValid = true;
            this->lodRayCacheHeightVersion = this->lodHeightVersion;
            this->lodRayCacheOrigin = ray.getOrigin();
            this->lodRayCacheDirection = ray.getDirection();
            this->lodRayCachePosition = position;
            this->lodRayCacheOrientation = orientation;
            this->lodRayCacheScale = scale;
            this->lodRayCacheResult = result;
            return result;
        }

        return this->planet->checkRayIntersect(ray, position, orientation, scale);
    }

    bool PlanetTerraComponent::lodRayIntersectLocal(const Ogre::Vector3& origin, const Ogre::Vector3& direction, Ogre::Real& outT) const
    {
        // Ray march against the LOD height function (planet-local, direction normalised).
        const Ogre::Real radius = this->lodRadius;
        const Ogre::Real detail = this->lodFineMargin();
        const Ogre::Real margin = detail * 2.0f + (this->lodHeightMax - this->lodHeightMin) * 0.25f + 5.0f;
        const Ogre::Real outerRadius = radius + this->lodHeightMax + margin;
        const Ogre::Real innerRadius = std::max(0.0f, radius + this->lodHeightMin - margin);

        // Segment inside the shell between the inner and outer bounding sphere
        const Ogre::Real b = origin.dotProduct(direction);
        const Ogre::Real cOuter = origin.squaredLength() - outerRadius * outerRadius;
        const Ogre::Real discOuter = b * b - cOuter;
        if (discOuter < 0.0f)
        {
            return false;
        }
        const Ogre::Real sqrtOuter = std::sqrt(discOuter);
        Ogre::Real tStart = std::max(0.0f, -b - sqrtOuter);
        Ogre::Real tEnd = -b + sqrtOuter;
        if (tEnd <= tStart)
        {
            return false;
        }
        const Ogre::Real cInner = origin.squaredLength() - innerRadius * innerRadius;
        const Ogre::Real discInner = b * b - cInner;
        if (discInner >= 0.0f)
        {
            const Ogre::Real tInner = -b - std::sqrt(discInner);
            if (tInner > tStart)
            {
                tEnd = std::min(tEnd, tInner);
            }
        }

        auto heightAbove = [this, &origin, &direction, radius](Ogre::Real t) -> Ogre::Real
        {
            const Ogre::Vector3 p = origin + direction * t;
            const Ogre::Real length = p.length();
            if (length < 1e-6f)
            {
                return -1.0f;
            }
            return length - (radius + this->getLodSurfaceHeight(p / length));
        };

        Ogre::Real t = tStart;
        Ogre::Real f = heightAbove(t);
        if (f <= 0.0f)
        {
            // Starts below the surface: like the triangle test (front faces only), no hit
            return false;
        }

        const Ogre::Real minStep = std::max(0.05f, this->lodTargetQuadSize->getReal() * 0.25f);
        const Ogre::Real maxStep = 100.0f;
        for (int iteration = 0; iteration < 4096 && t < tEnd; ++iteration)
        {
            // Steps relative to the height above ground (slopes up to ~60 degrees cannot be skipped), at least minStep
            const Ogre::Real step = Ogre::Math::Clamp(f * 0.5f, minStep, maxStep);
            const Ogre::Real tNext = std::min(t + step, tEnd);
            const Ogre::Real fNext = heightAbove(tNext);
            if (fNext <= 0.0f)
            {
                // Refine between t (above) and tNext (below)
                Ogre::Real low = t;
                Ogre::Real high = tNext;
                for (int i = 0; i < 20; ++i)
                {
                    const Ogre::Real mid = 0.5f * (low + high);
                    if (heightAbove(mid) > 0.0f)
                    {
                        low = mid;
                    }
                    else
                    {
                        high = mid;
                    }
                }
                outT = 0.5f * (low + high);
                return true;
            }
            t = tNext;
            f = fNext;
        }
        return false;
    }

    void PlanetTerraComponent::setSegmentsH(unsigned int s)
    {
        this->segmentsH->setValue(s);
        this->destroyPlanet();
        this->createPlanet();
        // Re-wire the new blendWeightTex after rebuild since a new TextureGpu was created.
        this->wireBlendTextureToPbsDatablock();
    }

    unsigned int PlanetTerraComponent::getSegmentsH() const
    {
        return this->segmentsH->getUInt();
    }

    void PlanetTerraComponent::setSegmentsV(unsigned int s)
    {
        this->segmentsV->setValue(s);
        this->destroyPlanet();
        this->createPlanet();
        this->wireBlendTextureToPbsDatablock();
    }

    unsigned int PlanetTerraComponent::getSegmentsV() const
    {
        return this->segmentsV->getUInt();
    }

    void PlanetTerraComponent::setBlendTexSize(unsigned int s)
    {
        this->blendTexSize->setValue(s);
        this->destroyPlanet();
        this->createPlanet();
        this->wireBlendTextureToPbsDatablock();
    }

    unsigned int PlanetTerraComponent::getBlendTexSize() const
    {
        return this->blendTexSize->getUInt();
    }

    void PlanetTerraComponent::setEditMode(const Ogre::String& m)
    {
        editMode->setListSelectedValue(m);
    }

    Ogre::String PlanetTerraComponent::getEditMode() const
    {
        return editMode->getListSelectedValue();
    }

    void PlanetTerraComponent::setBrushMode(const Ogre::String& m)
    {
        brushMode->setListSelectedValue(m);
    }

    Ogre::String PlanetTerraComponent::getBrushMode() const
    {
        return brushMode->getListSelectedValue();
    }

    void PlanetTerraComponent::setPaintLayer(const Ogre::String& l)
    {
        paintLayer->setListSelectedValue(l);
    }

    Ogre::String PlanetTerraComponent::getPaintLayer() const
    {
        return paintLayer->getListSelectedValue();
    }

    int PlanetTerraComponent::getPaintLayerId() const
    {
        return Ogre::StringConverter::parseInt(paintLayer->getListSelectedValue());
    }

    void PlanetTerraComponent::setBrushName(const Ogre::String& name)
    {
        brushName->setListSelectedValue(name);
        loadBrushImage(name);
    }

    Ogre::String PlanetTerraComponent::getBrushName() const
    {
        return brushName->getListSelectedValue();
    }

    void PlanetTerraComponent::setBrushSize(float s)
    {
        brushSize->setValue(s);
    }

    float PlanetTerraComponent::getBrushSize() const
    {
        return brushSize->getReal();
    }

    void PlanetTerraComponent::setBrushIntensity(float v)
    {
        brushIntensity->setValue(v);
    }

    float PlanetTerraComponent::getBrushIntensity() const
    {
        return this->brushIntensity->getReal();
    }

    void PlanetTerraComponent::setBaseUVScale(float scale)
    {
        if (scale < 0.1f)
        {
            scale = 0.1f;
        }

        this->baseUVScale->setValue(scale);

        if (!this->planet)
        {
            return;
        }

        this->planet->setBaseUVScale(scale);

        NOWA::GraphicsModule::RenderCommand cmd = [this]()
        {
            // Null out BEFORE destroy so GUI sees nullptr not dangling ptr
            this->gameObjectPtr->nullMovableObject();

            this->planet->rebuildDynamicBuffers();

            // Re-wire blend texture + UV sources since Item was recreated.
            // Do NOT call init() here — it would displace the ocean item
            // from the scene node and break PlanetOcean::destroy().
            // rebuildDynamicBuffers already attaches the new item to the node.
            // We only need movableObject updated — use assignMesh which does
            // exactly that without detaching other attached objects.
            this->gameObjectPtr->assignMesh(this->planet->getItem());

            this->wireBlendTextureToPbsDatablockInternal();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "PlanetTerraComponent::setBaseUVScale");
    }

    float PlanetTerraComponent::getBaseUVScale(void) const
    {
        return this->baseUVScale->getReal();
    }

    void PlanetTerraComponent::setDetailUVScale(float scale)
    {
        if (scale < 1.0f)
        {
            scale = 1.0f;
        }
        this->detailUVScale->setValue(scale);

        NOWA::GraphicsModule::RenderCommand cmd = [this, scale]()
        {
            if (!this->planet || !this->planet->getItem())
            {
                return;
            }

            Ogre::HlmsPbsDatablock* pbsDb = dynamic_cast<Ogre::HlmsPbsDatablock*>(this->planet->getItem()->getSubItem(0)->getDatablock());
            if (!pbsDb)
            {
                return;
            }

            // Detail layers 0-3 (while the LOD runs, its own tile size is used, see lodApplyTextureSetupInternal)
            if (true == this->lodTextureMode)
            {
                this->lodApplyTextureSetupInternal(pbsDb);
            }
            else
            {
                for (Ogre::uint8 layer = 0u; layer < 4u; ++layer)
                {
                    pbsDb->setDetailMapOffsetScale(layer, Ogre::Vector4(0.0f, 0.0f, scale, scale));
                }
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "PlanetTerraComponent::setDetailUVScale");
    }

    float PlanetTerraComponent::getDetailUVScale(void) const
    {
        return this->detailUVScale->getReal();
    }

    void PlanetTerraComponent::setBrushFalloff(float v)
    {
        this->brushFalloff->setValue(v);
    }

    float PlanetTerraComponent::getBrushFalloff() const
    {
        return this->brushFalloff->getReal();
    }

    // =========================================================================
    //  Planet LOD: cube-sphere chunk quadtree
    // =========================================================================
    //
    // Threading:
    //   Logic thread: quadtree selection, height sampling, CPU vertex generation, batch assembly.
    //   Render thread: VB/IB/VAO/Mesh/Item creation, attach/detach/destroy, property sync.
    //   The only shared state is LodChunkGpu::ready (atomic). Everything else is handed over
    //   by value (moved) into GraphicsModule render commands. No mutex.
    //
    // Chunks are attached directly to the planet scene node with planet-local vertex positions
    // (|pos| <= ~3000 m, float precision < 1 mm). So they move with the planet, GameObject::setVisible
    // (which only touches the attached objects of the node) also hides them, and SceneNode::setStatic
    // switches them together with the planet item.

    namespace
    {
        // Chunk meshes are rebuilt from the height function, never reloaded. A no-op loader only keeps
        // Ogre from logging "manually loaded, but no manual loader" for every chunk (log I/O per chunk).
        class LodChunkMeshLoader : public Ogre::ManualResourceLoader
        {
        public:
            void loadResource(Ogre::Resource* resource) override
            {
                (void)resource;
            }
        };
        LodChunkMeshLoader lodChunkMeshLoader;

        // Logic-thread time budget per planet and frame for LOD work (chunk CPU builds + collision tiles)
        constexpr double LOD_FRAME_BUDGET_MS = 2.0;

        inline double lodElapsedMs(const std::chrono::steady_clock::time_point& start)
        {
            return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        }

        constexpr int LOD_QUADS = 32;                 // quads per chunk edge
        constexpr int LOD_VERTS = LOD_QUADS + 1;      // vertices per chunk edge
        constexpr int LOD_GRID = LOD_VERTS + 2;       // vertices per edge incl. the extra ring for border normals
        constexpr size_t LOD_FLOATS_PER_VERTEX = 14u; // pos3 normal3 tangent4 uv0 2 uv1 2 (same layout as PlanetTerra)

        // Cube faces: U x V == axis (outward), so the grid triangles are CCW seen from outside.
        const Ogre::Vector3 LOD_FACE_AXIS[6] = {Ogre::Vector3(1.0f, 0.0f, 0.0f), Ogre::Vector3(-1.0f, 0.0f, 0.0f), Ogre::Vector3(0.0f, 1.0f, 0.0f), Ogre::Vector3(0.0f, -1.0f, 0.0f), Ogre::Vector3(0.0f, 0.0f, 1.0f), Ogre::Vector3(0.0f, 0.0f, -1.0f)};
        const Ogre::Vector3 LOD_FACE_U[6] = {Ogre::Vector3(0.0f, 0.0f, -1.0f), Ogre::Vector3(0.0f, 0.0f, 1.0f), Ogre::Vector3(1.0f, 0.0f, 0.0f), Ogre::Vector3(1.0f, 0.0f, 0.0f), Ogre::Vector3(1.0f, 0.0f, 0.0f), Ogre::Vector3(-1.0f, 0.0f, 0.0f)};
        const Ogre::Vector3 LOD_FACE_V[6] = {Ogre::Vector3(0.0f, 1.0f, 0.0f), Ogre::Vector3(0.0f, 1.0f, 0.0f), Ogre::Vector3(0.0f, 0.0f, -1.0f), Ogre::Vector3(0.0f, 0.0f, 1.0f), Ogre::Vector3(0.0f, 1.0f, 0.0f), Ogre::Vector3(0.0f, 1.0f, 0.0f)};

        inline float lodFade(float t)
        {
            return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
        }

        inline float lodLerp(float a, float b, float t)
        {
            return a + t * (b - a);
        }

        inline float lodGrad(int hash, float x, float y, float z)
        {
            const int h = hash & 15;
            const float u = (h < 8) ? x : y;
            const float v = (h < 4) ? y : ((h == 12 || h == 14) ? x : z);
            return ((h & 1) ? -u : u) + ((h & 2) ? -v : v);
        }

        inline float lodCatmullRom(float p0, float p1, float p2, float p3, float t)
        {
            const float t2 = t * t;
            const float t3 = t2 * t;
            return 0.5f * ((2.0f * p1) + (-p0 + p2) * t + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t2 + (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t3);
        }
    }

    uint64_t PlanetTerraComponent::lodMakeKey(int face, int level, int x, int y)
    {
        return (static_cast<uint64_t>(face & 0xFF) << 56) | (static_cast<uint64_t>(level & 0xFF) << 48) | (static_cast<uint64_t>(x & 0xFFFFFF) << 24) | static_cast<uint64_t>(y & 0xFFFFFF);
    }

    void PlanetTerraComponent::lodSplitKey(uint64_t key, int& face, int& level, int& x, int& y)
    {
        face = static_cast<int>((key >> 56) & 0xFF);
        level = static_cast<int>((key >> 48) & 0xFF);
        x = static_cast<int>((key >> 24) & 0xFFFFFF);
        y = static_cast<int>(key & 0xFFFFFF);
    }

    Ogre::Vector3 PlanetTerraComponent::lodFaceToDirection(int face, Ogre::Real s, Ogre::Real t)
    {
        // Equal-angle cube map: s, t in [-1, 1] map to +-45 degrees, so the cells are almost
        // equally sized over the whole face (no poles, no seam at theta = 0).
        const Ogre::Real a = std::tan(s * Ogre::Math::PI * 0.25f);
        const Ogre::Real b = std::tan(t * Ogre::Math::PI * 0.25f);
        Ogre::Vector3 dir = LOD_FACE_AXIS[face] + LOD_FACE_U[face] * a + LOD_FACE_V[face] * b;
        dir.normalise();
        return dir;
    }

    int PlanetTerraComponent::lodComputeMaxDepth(void) const
    {
        const Ogre::Real faceArc = this->lodRadius * Ogre::Math::HALF_PI;
        const Ogre::Real quadSize = std::max(0.1f, this->lodTargetQuadSize->getReal());
        const Ogre::Real ratio = faceArc / (static_cast<Ogre::Real>(LOD_QUADS) * quadSize);
        if (ratio <= 1.0f)
        {
            return 0;
        }
        const int depth = static_cast<int>(std::floor(std::log2(ratio) + 0.5f));
        return std::max(0, std::min(depth, 20));
    }

    void PlanetTerraComponent::lodBuildPermutation(unsigned int seed)
    {
        std::array<int, 256> p;
        for (int i = 0; i < 256; ++i)
        {
            p[i] = i;
        }
        std::mt19937 rng(seed);
        std::shuffle(p.begin(), p.end(), rng);
        for (int i = 0; i < 512; ++i)
        {
            this->lodPermutation[i] = p[i & 255];
        }
    }

    void PlanetTerraComponent::lodRefreshHeightSource(void)
    {
        // Height source = today's 64x64 PlanetTerra heights (sculpted and/or procedurally generated),
        // so the mountain shape seen from orbit stays exactly the same. Copied once (logic thread) so
        // that chunk generation never touches PlanetTerra while it is being edited.
        this->lodCoarseHeights.clear();
        this->lodMeshVertices.clear();
        if (nullptr == this->planet)
        {
            return;
        }

        const std::vector<Ogre::Vector3>& vertices = this->planet->getVertices();
        this->lodSegH = this->planet->getSegmentsH();
        this->lodSegV = this->planet->getSegmentsV();
        this->lodRadius = this->planet->getRadius();

        const size_t count = static_cast<size_t>(this->lodSegH + 1) * static_cast<size_t>(this->lodSegV + 1);
        if (this->lodSegH <= 0 || this->lodSegV <= 0 || vertices.size() < count)
        {
            return;
        }

        this->lodCoarseHeights.resize(count);
        this->lodHeightMin = std::numeric_limits<Ogre::Real>::max();
        this->lodHeightMax = -std::numeric_limits<Ogre::Real>::max();
        for (size_t i = 0u; i < count; ++i)
        {
            this->lodCoarseHeights[i] = vertices[i].length() - this->lodRadius;
            this->lodHeightMin = std::min(this->lodHeightMin, this->lodCoarseHeights[i]);
            this->lodHeightMax = std::max(this->lodHeightMax, this->lodCoarseHeights[i]);
        }
        // The exact editor triangles: city flatten areas are levelled to them (the city was placed on them in the editor)
        this->lodMeshVertices.assign(vertices.begin(), vertices.begin() + static_cast<std::ptrdiff_t>(count));
        this->lodRayCacheValid = false;

        // Crater cells depend on the radius and the crater attributes
        this->lodCraterRefreshParams();
        // Canyon noise scales depend on the radius and the canyon attributes
        this->lodCanyonRefreshParams();
    }

    Ogre::Real PlanetTerraComponent::lodCoarseHeight(const Ogre::Vector3& dir) const
    {
        if (true == this->lodCoarseHeights.empty())
        {
            return 0.0f;
        }

        // Same mapping as PlanetTerra::generateBaseSphere: row v from the north pole (phi), column h around Y (theta).
        const Ogre::Real phi = std::acos(Ogre::Math::Clamp(dir.y, -1.0f, 1.0f));
        Ogre::Real theta = std::atan2(dir.z, dir.x);
        if (theta < 0.0f)
        {
            theta += Ogre::Math::TWO_PI;
        }

        const int segH = this->lodSegH;
        const int segV = this->lodSegV;
        const Ogre::Real fv = phi / Ogre::Math::PI * static_cast<Ogre::Real>(segV);
        const Ogre::Real fh = theta / Ogre::Math::TWO_PI * static_cast<Ogre::Real>(segH);

        const int v1 = std::max(0, std::min(static_cast<int>(std::floor(fv)), segV - 1));
        const Ogre::Real tv = Ogre::Math::Clamp(fv - static_cast<Ogre::Real>(v1), 0.0f, 1.0f);
        const int hFloor = static_cast<int>(std::floor(fh));
        const Ogre::Real th = Ogre::Math::Clamp(fh - static_cast<Ogre::Real>(hFloor), 0.0f, 1.0f);

        const std::vector<float>& heights = this->lodCoarseHeights;
        auto at = [&heights, segH, segV](int v, int h) -> float
        {
            // Rows beyond a pole continue on the opposite meridian (theta + 180 degrees), so the
            // interpolation runs straight over the pole instead of clamping (no cone/crease at the pole).
            if (v < 0)
            {
                v = -v;
                h += segH / 2;
            }
            else if (v > segV)
            {
                v = 2 * segV - v;
                h += segH / 2;
            }
            v = std::max(0, std::min(v, segV));
            h = ((h % segH) + segH) % segH; // column segH duplicates column 0
            return heights[static_cast<size_t>(v) * static_cast<size_t>(segH + 1) + static_cast<size_t>(h)];
        };

        // Catmull-Rom passes exactly through the 64x64 vertex heights (same shape as from orbit),
        // but is smooth in between, so no single flat triangles are visible any more.
        float rows[4];
        for (int r = 0; r < 4; ++r)
        {
            const int v = v1 - 1 + r;
            rows[r] = lodCatmullRom(at(v, hFloor - 1), at(v, hFloor), at(v, hFloor + 1), at(v, hFloor + 2), th);
        }
        return lodCatmullRom(rows[0], rows[1], rows[2], rows[3], tv);
    }

    Ogre::Real PlanetTerraComponent::lodNoise3D(Ogre::Real x, Ogre::Real y, Ogre::Real z) const
    {
        // Improved Perlin noise, permutation seeded per planet (lodBuildPermutation).
        const Ogre::Real fx = std::floor(x);
        const Ogre::Real fy = std::floor(y);
        const Ogre::Real fz = std::floor(z);
        const int X = static_cast<int>(fx) & 255;
        const int Y = static_cast<int>(fy) & 255;
        const int Z = static_cast<int>(fz) & 255;
        x -= fx;
        y -= fy;
        z -= fz;
        const float u = lodFade(x);
        const float v = lodFade(y);
        const float w = lodFade(z);

        const std::array<int, 512>& p = this->lodPermutation;
        const int A = p[X] + Y;
        const int AA = p[A] + Z;
        const int AB = p[A + 1] + Z;
        const int B = p[X + 1] + Y;
        const int BA = p[B] + Z;
        const int BB = p[B + 1] + Z;

        return lodLerp(lodLerp(lodLerp(lodGrad(p[AA], x, y, z), lodGrad(p[BA], x - 1.0f, y, z), u), lodLerp(lodGrad(p[AB], x, y - 1.0f, z), lodGrad(p[BB], x - 1.0f, y - 1.0f, z), u), v),
            lodLerp(lodLerp(lodGrad(p[AA + 1], x, y, z - 1.0f), lodGrad(p[BA + 1], x - 1.0f, y, z - 1.0f), u), lodLerp(lodGrad(p[AB + 1], x, y - 1.0f, z - 1.0f), lodGrad(p[BB + 1], x - 1.0f, y - 1.0f, z - 1.0f), u), v), w);
    }

    Ogre::Real PlanetTerraComponent::lodDetailHeight(const Ogre::Vector3& dir) const
    {
        const Ogre::Real amplitude = this->lodDetailAmplitude->getReal();
        if (amplitude <= 0.0f)
        {
            return 0.0f;
        }

        // Octaves from 'LOD Detail Wavelength' down to 2x the quad size (finer would only alias).
        const Ogre::Real wavelength = std::max(1.0f, this->lodDetailWavelength->getReal());
        const Ogre::Real quadSize = std::max(0.1f, this->lodTargetQuadSize->getReal());
        const int octaves = std::max(1, std::min(static_cast<int>(std::floor(std::log2(wavelength / (2.0f * quadSize)))) + 1, 8));

        // Metres on the sphere / wavelength. The noise lattice is 3D, so there is no seam anywhere.
        const Ogre::Vector3 p = dir * (this->lodRadius / wavelength);

        Ogre::Real sum = 0.0f;
        Ogre::Real norm = 0.0f;
        Ogre::Real octaveAmplitude = 1.0f;
        Ogre::Real frequency = 1.0f;
        for (int o = 0; o < octaves; ++o)
        {
            // Offset per octave decorrelates the lattices
            const Ogre::Real offset = static_cast<Ogre::Real>(o) * 17.31f;
            Ogre::Real n = this->lodNoise3D(p.x * frequency + offset, p.y * frequency - offset, p.z * frequency + offset * 0.5f);
            if (0 == o)
            {
                // Largest octave ridged: small sharp crests instead of round bumps
                const Ogre::Real ridge = 1.0f - std::fabs(n);
                n = ridge * ridge * 2.0f - 1.0f;
            }
            sum += n * octaveAmplitude;
            norm += octaveAmplitude;
            octaveAmplitude *= 0.5f;
            frequency *= 2.0f;
        }
        return amplitude * sum / norm;
    }

    Ogre::Real PlanetTerraComponent::getLodSurfaceHeight(const Ogre::Vector3& dirLocal) const
    {
        Ogre::Vector3 dir = dirLocal;
        if (dir.squaredLength() < 1e-12f)
        {
            return 0.0f;
        }
        dir.normalise();
        // Same craters as the finest chunks and the collision tiles
        const Ogre::Real naturalHeight = this->lodCanyonApply(dir, this->lodCoarseHeight(dir)) + this->lodDetailHeight(dir) + this->lodCraterHeight(dir, lodCraterMinRadius(this->lodFinestQuadMetres()));
        const std::shared_ptr<const CityOccupancyGrid> grid = std::atomic_load(&this->cityOccupancy);
        return this->lodApplyCityFlatten(grid.get(), dir, naturalHeight);
    }

    bool PlanetTerraComponent::getLodTerrainUv(const Ogre::Vector3& dirLocal, Ogre::Vector2& outUv0, Ogre::Vector2& outUv1, Ogre::Real& outTileSize) const
    {
        if (false == this->lodRunning || dirLocal.squaredLength() < 1e-12f)
        {
            return false;
        }
        const Ogre::Vector3 dir = dirLocal.normalisedCopy();

        // Cube face and face parameters, the same as lodDirectionToKey
        const Ogre::Real ax = std::fabs(dir.x);
        const Ogre::Real ay = std::fabs(dir.y);
        const Ogre::Real az = std::fabs(dir.z);
        int face;
        if (ax >= ay && ax >= az)
        {
            face = dir.x >= 0.0f ? 0 : 1;
        }
        else if (ay >= az)
        {
            face = dir.y >= 0.0f ? 2 : 3;
        }
        else
        {
            face = dir.z >= 0.0f ? 4 : 5;
        }
        const Ogre::Real major = std::max(1e-6f, dir.dotProduct(LOD_FACE_AXIS[face]));
        const Ogre::Real s = std::atan(dir.dotProduct(LOD_FACE_U[face]) / major) * 4.0f / Ogre::Math::PI;
        const Ogre::Real t = std::atan(dir.dotProduct(LOD_FACE_V[face]) / major) * 4.0f / Ogre::Math::PI;

        if (this->lodAtlasFaceSize > 0)
        {
            outUv0 = this->lodAtlasUv(face, s, t);
        }
        else
        {
            Ogre::Real u = std::atan2(dir.z, dir.x) / Ogre::Math::TWO_PI;
            if (u < 0.0f)
            {
                u += 1.0f;
            }
            outUv0 = Ogre::Vector2(u, std::acos(Ogre::Math::Clamp(dir.y, -1.0f, 1.0f)) / Ogre::Math::PI);
        }

        // Tile size of the finest level (same rule as lodBuildChunkData)
        const Ogre::Real radius = this->lodRadius;
        const int n = 1 << this->lodMaxDepth;
        Ogre::Real tileSize = std::max(0.1f, this->lodTextureTileSize->getReal());
        const Ogre::Real chunkEdge = radius * Ogre::Math::HALF_PI / static_cast<Ogre::Real>(n);
        const Ogre::Real detailDistance = std::max(1.0f, this->lodTextureDetailDistance->getReal());
        if (chunkEdge > detailDistance)
        {
            tileSize *= std::exp2(std::ceil(std::log2(chunkEdge / detailDistance)));
        }
        const Ogre::Real uv1Scale = Ogre::Math::PI * 0.25f * radius / tileSize;
        outUv1 = Ogre::Vector2(s * uv1Scale, t * uv1Scale);
        outTileSize = tileSize;
        return true;
    }

    bool PlanetTerraComponent::lodMeshHeight(const Ogre::Vector3& dir, Ogre::Real& outHeight) const
    {
        Ogre::Real t = 0.0f;
        if (false == meshGridRay(this->lodMeshVertices, this->lodSegH, this->lodSegV, dir, t, nullptr))
        {
            return false;
        }
        outHeight = t - this->lodRadius;
        return true;
    }

    Ogre::Real PlanetTerraComponent::cityFlattenWeight(const CityOccupancyGrid& grid, const Ogre::Vector3& dir)
    {
        const Ogre::Vector3 point = dir * grid.radius;
        const int x = static_cast<int>(std::floor(point.x / grid.cellSize));
        const int y = static_cast<int>(std::floor(point.y / grid.cellSize));
        const int z = static_cast<int>(std::floor(point.z / grid.cellSize));
        const auto found = grid.cells.find(occupancyCellKey(x, y, z));
        if (found == grid.cells.end())
        {
            return 0.0f;
        }

        Ogre::Real weight = 0.0f;
        for (const uint32_t areaIndex : found->second)
        {
            const OccupiedArea& area = grid.areas[areaIndex];
            if (false == area.flatten || dir.dotProduct(area.centreDir) <= 0.0f)
            {
                continue;
            }
            // Distance to the rectangle in its tangent plane (0 inside)
            const Ogre::Vector3 offset = point - area.centreDir * grid.radius;
            const Ogre::Vector3 axisV = area.centreDir.crossProduct(area.axisU);
            const Ogre::Real du = std::max(0.0f, std::abs(offset.dotProduct(area.axisU)) - area.halfU);
            const Ogre::Real dv = std::max(0.0f, std::abs(offset.dotProduct(axisV)) - area.halfV);
            const Ogre::Real distanceSquared = du * du + dv * dv;
            if (distanceSquared <= 0.0f)
            {
                return 1.0f;
            }
            if (area.flattenFalloff <= 0.0f)
            {
                continue;
            }
            const Ogre::Real x01 = std::sqrt(distanceSquared) / area.flattenFalloff;
            if (x01 >= 1.0f)
            {
                continue;
            }
            // Smoothstep: no kink at the rectangle border, none where the natural terrain takes over
            const Ogre::Real s = 1.0f - x01;
            weight = std::max(weight, s * s * (3.0f - 2.0f * s));
        }
        return weight;
    }

    Ogre::Real PlanetTerraComponent::lodApplyCityFlatten(const CityOccupancyGrid* grid, const Ogre::Vector3& dir, Ogre::Real naturalHeight) const
    {
        if (nullptr == grid || (false == grid->hasFlatten && false == grid->hasCarve))
        {
            return naturalHeight;
        }
        Ogre::Real height = naturalHeight;
        if (true == grid->hasFlatten)
        {
            const Ogre::Real weight = cityFlattenWeight(*grid, dir);
            Ogre::Real groundHeight = naturalHeight;
            if (weight > 0.0f && true == this->lodMeshHeight(dir, groundHeight))
            {
                height = naturalHeight + (groundHeight - naturalHeight) * weight;
            }
        }
        if (true == grid->hasCarve)
        {
            height = this->cityCarveHeight(*grid, dir, height);
        }
        return height;
    }

    Ogre::Real PlanetTerraComponent::cityCarveHeight(const CityOccupancyGrid& grid, const Ogre::Vector3& dir, Ogre::Real height) const
    {
        const Ogre::Vector3 point = dir * grid.radius;
        const int x = static_cast<int>(std::floor(point.x / grid.cellSize));
        const int y = static_cast<int>(std::floor(point.y / grid.cellSize));
        const int z = static_cast<int>(std::floor(point.z / grid.cellSize));
        const auto found = grid.cells.find(occupancyCellKey(x, y, z));
        if (found == grid.cells.end())
        {
            return height;
        }

        // Every carve area pulls the ground down towards its own carve height, the lowest result wins (overlapping river pieces stay seamless)
        Ogre::Real result = height;
        for (const uint32_t areaIndex : found->second)
        {
            const OccupiedArea& area = grid.areas[areaIndex];
            if (false == area.carve || dir.dotProduct(area.centreDir) <= 0.0f)
            {
                continue;
            }
            const Ogre::Vector3 offset = point - area.centreDir * grid.radius;
            const Ogre::Vector3 axisV = area.centreDir.crossProduct(area.axisU);
            const Ogre::Real du = std::max(0.0f, std::abs(offset.dotProduct(area.axisU)) - area.halfU);
            const Ogre::Real dv = std::max(0.0f, std::abs(offset.dotProduct(axisV)) - area.halfV);
            const Ogre::Real distanceSquared = du * du + dv * dv;
            Ogre::Real weight = 1.0f;
            if (distanceSquared > 0.0f)
            {
                if (area.carveFalloff <= 0.0f)
                {
                    continue;
                }
                const Ogre::Real x01 = std::sqrt(distanceSquared) / area.carveFalloff;
                if (x01 >= 1.0f)
                {
                    continue;
                }
                const Ogre::Real s = 1.0f - x01;
                weight = s * s * (3.0f - 2.0f * s);
            }
            const Ogre::Real carveHeight = area.carveRadius - this->lodRadius;
            if (carveHeight >= height)
            {
                continue;
            }
            result = std::min(result, height + (carveHeight - height) * weight);
        }
        return result;
    }

    Ogre::Real PlanetTerraComponent::lodFinestQuadMetres(void) const
    {
        return this->lodRadius * Ogre::Math::HALF_PI / static_cast<Ogre::Real>(1 << this->lodMaxDepth) / static_cast<Ogre::Real>(LOD_QUADS);
    }

    Ogre::Real PlanetTerraComponent::lodFineMargin(void) const
    {
        const Ogre::Real canyonExtent = false == this->canyonActive ? 0.0f : this->canyonDepthValue + this->mesaStepValue;
        return std::fabs(this->lodDetailAmplitude->getReal()) + (true == this->craterLevels.empty() ? 0.0f : this->craterMaxExtent) + canyonExtent;
    }

    bool PlanetTerraComponent::sampleEditorSurfaceLocal(const Ogre::Vector3& dirLocal, Ogre::Vector3& outLocalPos) const
    {
        if (nullptr == this->planet || dirLocal.squaredLength() < 1e-12f)
        {
            return false;
        }
        // PlanetTerra samples in its own local space (planet centre = origin, no rotation), see sampleHeightAndNormalAtDirection
        Ogre::Vector3 localNormal = Ogre::Vector3::UNIT_Y;
        return this->planet->sampleHeightAndNormalAtDirection(dirLocal.normalisedCopy(), outLocalPos, localNormal);
    }

    bool PlanetTerraComponent::isLodActive(void) const
    {
        return true == this->lodRunning && false == this->lodCoarseHeights.empty();
    }

    bool PlanetTerraComponent::sampleSurfaceLocal(const Ogre::Vector3& dirLocal, Ogre::Vector3& outLocalPos, Ogre::Vector3& outLocalNormal) const
    {
        if (false == this->isLodActive() || dirLocal.squaredLength() < 1e-12f)
        {
            return false;
        }

        const Ogre::Vector3 dir = dirLocal.normalisedCopy();
        const Ogre::Real radius = this->lodRadius;

        const Ogre::Vector3 p0 = dir * (radius + this->getLodSurfaceHeight(dir));

        // Normal from two neighbour samples one quad away (same scale as the chunk normals)
        const Ogre::Vector3 tangentA = dir.perpendicular().normalisedCopy();
        const Ogre::Vector3 tangentB = dir.crossProduct(tangentA).normalisedCopy();
        const Ogre::Real step = std::max(0.25f, this->lodTargetQuadSize->getReal()) / std::max(1.0f, radius);

        const Ogre::Vector3 dirA = (dir + tangentA * step).normalisedCopy();
        const Ogre::Vector3 dirB = (dir + tangentB * step).normalisedCopy();
        const Ogre::Vector3 pA = dirA * (radius + this->getLodSurfaceHeight(dirA));
        const Ogre::Vector3 pB = dirB * (radius + this->getLodSurfaceHeight(dirB));

        Ogre::Vector3 normal = (pA - p0).crossProduct(pB - p0);
        if (normal.squaredLength() < 1e-12f)
        {
            normal = dir;
        }
        normal.normalise();
        if (normal.dotProduct(dir) < 0.0f)
        {
            normal = -normal;
        }

        outLocalPos = p0;
        outLocalNormal = normal;
        return true;
    }

    // =========================================================================
    //  Shared surface queries (ProceduralCityComponent, PlanetFoliageComponent)
    // =========================================================================

    void PlanetTerraComponent::markLayerSnapshotDirty(void)
    {
        this->layerSnapshotDirty.store(true);
    }

    std::shared_ptr<const PlanetTerraComponent::LayerSnapshot> PlanetTerraComponent::getLayerSnapshot(void) const
    {
        if (true == this->layerSnapshotDirty.exchange(false))
        {
            std::shared_ptr<LayerSnapshot> snapshot = std::make_shared<LayerSnapshot>();
            if (nullptr != this->planet)
            {
                snapshot->size = this->planet->getBlendTexSize();
                snapshot->data = this->planet->getBlendDataCopy();
                const size_t expected = static_cast<size_t>(std::max(0, snapshot->size)) * static_cast<size_t>(std::max(0, snapshot->size)) * 4u;
                if (snapshot->size <= 0 || snapshot->data.size() < expected)
                {
                    // No painted layers (e.g. a moon without blend map)
                    snapshot->data.clear();
                    snapshot->size = 0;
                }
            }
            else
            {
                // Planet not built yet: try again on the next query
                this->layerSnapshotDirty.store(true);
            }
            std::atomic_store(&this->layerSnapshot, std::shared_ptr<const LayerSnapshot>(snapshot));
        }
        return std::atomic_load(&this->layerSnapshot);
    }

    bool PlanetTerraComponent::hasLayerWeights(void) const
    {
        const std::shared_ptr<const LayerSnapshot> snapshot = this->getLayerSnapshot();
        return nullptr != snapshot && snapshot->size > 0;
    }

    Ogre::Vector4 PlanetTerraComponent::sampleLayerWeights(const Ogre::Vector3& dirLocal) const
    {
        const std::shared_ptr<const LayerSnapshot> snapshot = this->getLayerSnapshot();
        if (nullptr == snapshot || snapshot->size <= 0 || dirLocal.squaredLength() < 1e-12f)
        {
            return Ogre::Vector4(1.0f, 1.0f, 1.0f, 1.0f);
        }

        // Same mapping as the PlanetTerra UV sphere: dir = (sin(phi) cos(theta), cos(phi), sin(phi) sin(theta)), u = theta / 2pi, v = phi / pi
        const Ogre::Vector3 dir = dirLocal.normalisedCopy();
        Ogre::Real theta = std::atan2(dir.z, dir.x);
        if (theta < 0.0f)
        {
            theta += Ogre::Math::TWO_PI;
        }
        const Ogre::Real phi = std::acos(Ogre::Math::Clamp(dir.y, -1.0f, 1.0f));

        // Bilinear between the texel centres: wraps around in u, clamps at the poles in v
        const int size = snapshot->size;
        const Ogre::Real fx = theta / Ogre::Math::TWO_PI * static_cast<Ogre::Real>(size) - 0.5f;
        const Ogre::Real fy = Ogre::Math::Clamp(phi / Ogre::Math::PI * static_cast<Ogre::Real>(size) - 0.5f, 0.0f, static_cast<Ogre::Real>(size - 1));
        const int x0 = static_cast<int>(std::floor(fx));
        const int y0 = static_cast<int>(std::floor(fy));
        const Ogre::Real tx = fx - static_cast<Ogre::Real>(x0);
        const Ogre::Real ty = fy - static_cast<Ogre::Real>(y0);
        const int xa = ((x0 % size) + size) % size;
        const int xb = (xa + 1) % size;
        const int ya = std::min(std::max(y0, 0), size - 1);
        const int yb = std::min(ya + 1, size - 1);

        const std::vector<uint8_t>& data = snapshot->data;
        auto texel = [&data, size](int x, int y) -> Ogre::Vector4
        {
            const size_t index = (static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x)) * 4u;
            return Ogre::Vector4(data[index + 0u], data[index + 1u], data[index + 2u], data[index + 3u]);
        };

        const Ogre::Vector4 top = texel(xa, ya) * (1.0f - tx) + texel(xb, ya) * tx;
        const Ogre::Vector4 bottom = texel(xa, yb) * (1.0f - tx) + texel(xb, yb) * tx;
        return (top * (1.0f - ty) + bottom * ty) / 255.0f;
    }

    Ogre::Real PlanetTerraComponent::getSeaRadius(void) const
    {
        if (nullptr == this->gameObjectPtr)
        {
            return 0.0f;
        }

        // Reads the PlanetOceanComponent on the same game object by its attributes (no plugin link), like the shore map
        for (auto& component : *this->gameObjectPtr->getComponents())
        {
            GameObjectCompPtr componentPtr = std::get<COMPONENT>(component);
            if (nullptr == componentPtr || "PlanetOceanComponent" != componentPtr->getClassName())
            {
                continue;
            }

            Variant* activatedAttribute = componentPtr->getAttribute("Activated");
            Variant* radiusAttribute = componentPtr->getAttribute("Radius");
            if (nullptr == radiusAttribute || (nullptr != activatedAttribute && false == activatedAttribute->getBool()))
            {
                continue;
            }
            return std::max(0.0f, radiusAttribute->getReal());
        }
        return 0.0f;
    }

    bool PlanetTerraComponent::sampleSurfaceInfo(const Ogre::Vector3& dirLocal, SurfaceInfo& outInfo, bool cityGround) const
    {
        if (dirLocal.squaredLength() < 1e-12f)
        {
            return false;
        }
        const Ogre::Vector3 dir = dirLocal.normalisedCopy();

        Ogre::Vector3 localPos = Ogre::Vector3::ZERO;
        Ogre::Vector3 localNormal = dir;
        bool found = false;
        if (false == cityGround && true == this->isLodActive())
        {
            // Planet LOD running: exactly the visible chunk surface
            found = this->sampleSurfaceLocal(dir, localPos, localNormal);
        }
        if (false == found && nullptr != this->planet)
        {
            // The exact rendered triangles first (the bilinear sample can lie up to metres below a triangle on uneven ground)
            found = this->sampleMeshSurfaceLocal(dir, localPos, localNormal);
            if (false == found)
            {
                found = this->planet->sampleHeightAndNormalAtDirection(dir, localPos, localNormal);
            }
        }
        if (false == found)
        {
            return false;
        }

        if (localNormal.squaredLength() < 1e-12f)
        {
            localNormal = dir;
        }
        localNormal.normalise();

        const Ogre::Real baseRadius = nullptr != this->planet ? this->planet->getRadius() : this->radius->getReal();
        const Ogre::Real seaRadius = this->getSeaRadius();

        outInfo.localPos = localPos;
        outInfo.localNormal = localNormal;
        outInfo.height = localPos.length() - baseRadius;
        outInfo.slopeDegrees = Ogre::Radian(std::acos(Ogre::Math::Clamp(localNormal.dotProduct(dir), -1.0f, 1.0f))).valueDegrees();
        outInfo.layerWeights = this->sampleLayerWeights(dir);
        const std::shared_ptr<const CityOccupancyGrid> occupancyGrid = std::atomic_load(&this->cityOccupancy);
        outInfo.underWater = (seaRadius > 0.0f && localPos.length() < seaRadius) || (nullptr != occupancyGrid && true == occupancyGrid->hasWater && true == occupancyContains(*occupancyGrid, dir, true));
        outInfo.cityOccupied = nullptr != occupancyGrid && false == occupancyGrid->areas.empty() && true == occupancyContains(*occupancyGrid, dir, false);
        return true;
    }

    bool PlanetTerraComponent::sampleMeshSurfaceLocal(const Ogre::Vector3& dirLocal, Ogre::Vector3& outLocalPos, Ogre::Vector3& outLocalNormal) const
    {
        if (nullptr == this->planet || dirLocal.squaredLength() < 1e-12f)
        {
            return false;
        }
        const Ogre::Vector3 dir = dirLocal.normalisedCopy();
        Ogre::Real t = 0.0f;
        Ogre::Vector3 normal = dir;
        if (false == meshGridRay(this->planet->getVertices(), this->planet->getSegmentsH(), this->planet->getSegmentsV(), dir, t, &normal))
        {
            return false;
        }
        outLocalPos = dir * t;
        outLocalNormal = normal;
        return true;
    }

    bool PlanetTerraComponent::meshGridRay(const std::vector<Ogre::Vector3>& vertices, int segH, int segV, const Ogre::Vector3& dir, Ogre::Real& outT, Ogre::Vector3* outNormal)
    {
        if (segH <= 0 || segV <= 0 || vertices.size() < static_cast<size_t>((segH + 1) * (segV + 1)))
        {
            return false;
        }

        // Quad of the lat/lon grid (same mapping as PlanetTerra::generateBaseSphere: row v from the north pole, column h around Y)
        const Ogre::Real phi = std::acos(Ogre::Math::Clamp(dir.y, -1.0f, 1.0f));
        Ogre::Real theta = std::atan2(dir.z, dir.x);
        if (theta < 0.0f)
        {
            theta += Ogre::Math::TWO_PI;
        }
        const int v0 = std::max(0, std::min(static_cast<int>(std::floor(phi / Ogre::Math::PI * static_cast<Ogre::Real>(segV))), segV - 1));
        const int h0 = std::max(0, std::min(static_cast<int>(std::floor(theta / Ogre::Math::TWO_PI * static_cast<Ogre::Real>(segH))), segH - 1));

        // Moeller-Trumbore, ray from the planet centre along dir. Returns t > 0 of the hit, or -1.
        auto rayTriangle = [&dir](const Ogre::Vector3& a, const Ogre::Vector3& b, const Ogre::Vector3& c) -> Ogre::Real
        {
            const Ogre::Vector3 e1 = b - a;
            const Ogre::Vector3 e2 = c - a;
            const Ogre::Vector3 p = dir.crossProduct(e2);
            const Ogre::Real det = e1.dotProduct(p);
            if (std::abs(det) < 1e-12f)
            {
                return -1.0f;
            }
            const Ogre::Real invDet = 1.0f / det;
            const Ogre::Vector3 s = -a;
            const Ogre::Real u = s.dotProduct(p) * invDet;
            if (u < -1e-5f || u > 1.0f + 1e-5f)
            {
                return -1.0f;
            }
            const Ogre::Vector3 q = s.crossProduct(e1);
            const Ogre::Real v = dir.dotProduct(q) * invDet;
            if (v < -1e-5f || u + v > 1.0f + 1e-5f)
            {
                return -1.0f;
            }
            const Ogre::Real t = e2.dotProduct(q) * invDet;
            return t > 0.0f ? t : -1.0f;
        };

        // The quad itself first, then its neighbours: edges along a latitude are not great circles, a ray close to one may hit the next row
        static const int OFFSETS[9][2] = {{0, 0}, {-1, 0}, {1, 0}, {0, -1}, {0, 1}, {-1, -1}, {-1, 1}, {1, -1}, {1, 1}};
        for (int k = 0; k < 9; ++k)
        {
            const int v = v0 + OFFSETS[k][0];
            if (v < 0 || v >= segV)
            {
                continue;
            }
            const int h = ((h0 + OFFSETS[k][1]) % segH + segH) % segH;

            const size_t tl = static_cast<size_t>(v * (segH + 1) + h);
            const size_t tr = tl + 1u;
            const size_t bl = static_cast<size_t>((v + 1) * (segH + 1) + h);
            const size_t br = bl + 1u;

            // The two triangles exactly like PlanetTerra::generateBaseSphere: (tl, tr, bl) and (tr, br, bl)
            const size_t triangles[2][3] = {{tl, tr, bl}, {tr, br, bl}};
            for (int tri = 0; tri < 2; ++tri)
            {
                const Ogre::Vector3& a = vertices[triangles[tri][0]];
                const Ogre::Vector3& b = vertices[triangles[tri][1]];
                const Ogre::Vector3& c = vertices[triangles[tri][2]];
                const Ogre::Real t = rayTriangle(a, b, c);
                if (t > 0.0f)
                {
                    Ogre::Vector3 normal = (b - a).crossProduct(c - a);
                    if (normal.squaredLength() < 1e-12f)
                    {
                        // Degenerate triangle at a pole
                        continue;
                    }
                    if (nullptr != outNormal)
                    {
                        normal.normalise();
                        if (normal.dotProduct(dir) < 0.0f)
                        {
                            normal = -normal;
                        }
                        *outNormal = normal;
                    }
                    outT = t;
                    return true;
                }
            }
        }
        return false;
    }

    bool PlanetTerraComponent::isUnderWater(const Ogre::Vector3& dirLocal) const
    {
        const Ogre::Real seaRadius = this->getSeaRadius();
        if (seaRadius <= 0.0f)
        {
            const std::shared_ptr<const CityOccupancyGrid> grid = std::atomic_load(&this->cityOccupancy);
            return nullptr != grid && true == grid->hasWater && dirLocal.squaredLength() >= 1e-12f && true == occupancyContains(*grid, dirLocal.normalisedCopy(), true);
        }
        SurfaceInfo info;
        return true == this->sampleSurfaceInfo(dirLocal, info) && true == info.underWater;
    }

    Ogre::Real PlanetTerraComponent::sampleSlopeDegrees(const Ogre::Vector3& dirLocal) const
    {
        SurfaceInfo info;
        if (false == this->sampleSurfaceInfo(dirLocal, info))
        {
            return 0.0f;
        }
        return info.slopeDegrees;
    }

    uint64_t PlanetTerraComponent::occupancyCellKey(int x, int y, int z)
    {
        // 21 bits per axis, offset so negative cells stay positive
        const uint64_t ux = static_cast<uint64_t>(static_cast<int64_t>(x) + 0x100000) & 0x1FFFFFull;
        const uint64_t uy = static_cast<uint64_t>(static_cast<int64_t>(y) + 0x100000) & 0x1FFFFFull;
        const uint64_t uz = static_cast<uint64_t>(static_cast<int64_t>(z) + 0x100000) & 0x1FFFFFull;
        return ux | (uy << 21) | (uz << 42);
    }

    void PlanetTerraComponent::publishCityOccupancy(std::unordered_map<unsigned long, std::vector<OccupiedArea>>&& areasByOwner)
    {
        std::shared_ptr<CityOccupancyGrid> grid = std::make_shared<CityOccupancyGrid>();
        grid->radius = std::max(1.0f, nullptr != this->planet ? this->planet->getRadius() : this->radius->getReal());
        grid->cellSize = 32.0f;
        grid->areasByOwner = std::move(areasByOwner);

        // FNV-1a over the flatten areas: the terrain is only rebuilt when they really changed
        uint64_t flattenHash = 1469598103934665603ull;
        auto hashReal = [&flattenHash](Ogre::Real value)
        {
            uint32_t bits = 0u;
            std::memcpy(&bits, &value, sizeof(bits));
            for (int i = 0; i < 4; ++i)
            {
                flattenHash ^= static_cast<uint64_t>((bits >> (i * 8)) & 0xFFu);
                flattenHash *= 1099511628211ull;
            }
        };

        for (const auto& ownerEntry : grid->areasByOwner)
        {
            for (const OccupiedArea& source : ownerEntry.second)
            {
                OccupiedArea area = source;
                if (area.centreDir.squaredLength() < 1e-12f || area.halfU <= 0.0f || area.halfV <= 0.0f)
                {
                    continue;
                }
                area.centreDir.normalise();
                // axisU must lie in the tangent plane at the centre
                area.axisU = area.axisU - area.centreDir * area.axisU.dotProduct(area.centreDir);
                if (area.axisU.squaredLength() < 1e-12f)
                {
                    area.axisU = area.centreDir.perpendicular();
                }
                area.axisU.normalise();
                area.flattenFalloff = std::max(0.0f, area.flattenFalloff);
                area.carveFalloff = std::max(0.0f, area.carveFalloff);
                if (true == area.water)
                {
                    grid->hasWater = true;
                }

                if (true == area.flatten)
                {
                    grid->hasFlatten = true;
                    hashReal(area.centreDir.x);
                    hashReal(area.centreDir.y);
                    hashReal(area.centreDir.z);
                    hashReal(area.axisU.x);
                    hashReal(area.axisU.y);
                    hashReal(area.axisU.z);
                    hashReal(area.halfU);
                    hashReal(area.halfV);
                    hashReal(area.flattenFalloff);
                }
                if (true == area.carve)
                {
                    grid->hasCarve = true;
                    hashReal(area.centreDir.x);
                    hashReal(area.centreDir.y);
                    hashReal(area.centreDir.z);
                    hashReal(area.axisU.x);
                    hashReal(area.axisU.y);
                    hashReal(area.axisU.z);
                    hashReal(area.halfU);
                    hashReal(area.halfV);
                    hashReal(area.carveRadius);
                    hashReal(area.carveFalloff);
                }

                const uint32_t areaIndex = static_cast<uint32_t>(grid->areas.size());
                grid->areas.push_back(area);

                // Every cell the bounding cube of the rectangle touches (the surface points are tested on the base sphere), flatten falloff included
                const Ogre::Vector3 centre = area.centreDir * grid->radius;
                const Ogre::Real falloffReach = std::max(true == area.flatten ? area.flattenFalloff : 0.0f, true == area.carve ? area.carveFalloff : 0.0f);
                const Ogre::Real reach = std::sqrt((area.halfU + falloffReach) * (area.halfU + falloffReach) + (area.halfV + falloffReach) * (area.halfV + falloffReach)) + 1.0f;
                const int minX = static_cast<int>(std::floor((centre.x - reach) / grid->cellSize));
                const int minY = static_cast<int>(std::floor((centre.y - reach) / grid->cellSize));
                const int minZ = static_cast<int>(std::floor((centre.z - reach) / grid->cellSize));
                const int maxX = static_cast<int>(std::floor((centre.x + reach) / grid->cellSize));
                const int maxY = static_cast<int>(std::floor((centre.y + reach) / grid->cellSize));
                const int maxZ = static_cast<int>(std::floor((centre.z + reach) / grid->cellSize));
                for (int x = minX; x <= maxX; ++x)
                {
                    for (int y = minY; y <= maxY; ++y)
                    {
                        for (int z = minZ; z <= maxZ; ++z)
                        {
                            grid->cells[occupancyCellKey(x, y, z)].push_back(areaIndex);
                        }
                    }
                }
            }
        }

        if (false == grid->hasFlatten && false == grid->hasCarve)
        {
            flattenHash = 0u;
        }

        std::atomic_store(&this->cityOccupancy, std::shared_ptr<const CityOccupancyGrid>(grid));
        this->cityOccupancyVersion.fetch_add(1u);

        // Levelled terrain changed: lodUpdate rebuilds all chunks and collision tiles
        if (flattenHash != this->cityFlattenHash)
        {
            this->cityFlattenHash = flattenHash;
            this->cityFlattenChanged.store(true);
        }
    }

    void PlanetTerraComponent::setCityOccupiedAreas(unsigned long ownerId, const std::vector<OccupiedArea>& areas)
    {
        std::unordered_map<unsigned long, std::vector<OccupiedArea>> areasByOwner;
        const std::shared_ptr<const CityOccupancyGrid> current = std::atomic_load(&this->cityOccupancy);
        if (nullptr != current)
        {
            areasByOwner = current->areasByOwner;
        }
        if (true == areas.empty())
        {
            areasByOwner.erase(ownerId);
        }
        else
        {
            areasByOwner[ownerId] = areas;
        }
        this->publishCityOccupancy(std::move(areasByOwner));
    }

    void PlanetTerraComponent::clearCityOccupiedAreas(unsigned long ownerId)
    {
        const std::shared_ptr<const CityOccupancyGrid> current = std::atomic_load(&this->cityOccupancy);
        if (nullptr == current || current->areasByOwner.find(ownerId) == current->areasByOwner.end())
        {
            return;
        }
        std::unordered_map<unsigned long, std::vector<OccupiedArea>> areasByOwner = current->areasByOwner;
        areasByOwner.erase(ownerId);
        this->publishCityOccupancy(std::move(areasByOwner));
    }

    bool PlanetTerraComponent::isCityOccupied(const Ogre::Vector3& dirLocal) const
    {
        const std::shared_ptr<const CityOccupancyGrid> grid = std::atomic_load(&this->cityOccupancy);
        if (nullptr == grid || true == grid->areas.empty() || dirLocal.squaredLength() < 1e-12f)
        {
            return false;
        }
        return occupancyContains(*grid, dirLocal.normalisedCopy(), false);
    }

    bool PlanetTerraComponent::occupancyContains(const CityOccupancyGrid& grid, const Ogre::Vector3& dir, bool waterOnly)
    {
        const Ogre::Vector3 point = dir * grid.radius;
        const int x = static_cast<int>(std::floor(point.x / grid.cellSize));
        const int y = static_cast<int>(std::floor(point.y / grid.cellSize));
        const int z = static_cast<int>(std::floor(point.z / grid.cellSize));
        const auto found = grid.cells.find(occupancyCellKey(x, y, z));
        if (found == grid.cells.end())
        {
            return false;
        }

        for (const uint32_t areaIndex : found->second)
        {
            const OccupiedArea& area = grid.areas[areaIndex];
            if ((true == waterOnly && false == area.water) || dir.dotProduct(area.centreDir) <= 0.0f)
            {
                continue;
            }
            const Ogre::Vector3 offset = point - area.centreDir * grid.radius;
            if (std::abs(offset.dotProduct(area.axisU)) > area.halfU)
            {
                continue;
            }
            const Ogre::Vector3 axisV = area.centreDir.crossProduct(area.axisU);
            if (std::abs(offset.dotProduct(axisV)) <= area.halfV)
            {
                return true;
            }
        }
        return false;
    }

    unsigned int PlanetTerraComponent::getCityOccupancyVersion(void) const
    {
        return this->cityOccupancyVersion.load();
    }

    void PlanetTerraComponent::lodStart(void)
    {
        if (true == this->lodRunning || nullptr == this->planet || false == this->lodEnabled->getBool())
        {
            return;
        }

        this->lodRefreshHeightSource();
        if (true == this->lodCoarseHeights.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetTerraComponent] LOD: no height data for '" + this->gameObjectPtr->getName() + "', LOD not started.");
            return;
        }

        this->lodBuildPermutation(static_cast<unsigned int>(this->gameObjectPtr->getId() & 0xFFFFFFFFul));
        this->lodMaxDepth = this->lodComputeMaxDepth();
        this->lodChunks.clear();
        this->lodSplitNodes.clear();
        this->lodDesiredLeaves.clear();
        this->lodDesiredSet.clear();
        this->lodRenderedKeys.clear();
        this->lodBatch = LodRenderBatch();
        this->lodLastCameraLocal = Ogre::Vector3(std::numeric_limits<Ogre::Real>::max());
        this->lodSelectionRequested = true;
        this->lodRenderDirty = true;
        this->lodCoarseVisible = true;
        this->lodSyncTimer = 0.0f;
        ++this->lodHeightVersion;
        this->lodRunning = true;
        this->lodTextureMode = true;

        // Blend weight map as 6 cube faces for the chunks (clean poles, no seam). Bound once the chunks replace the 64x64 mesh.
        this->lodBuildBlendAtlas();

        // UV set 1 of the chunks is in tiles of 'LOD Texture Tile Size': base + detail maps use it.
        PlanetTerra* p = this->planet;
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, p]()
        {
            this->lodCreateAtlasTextureInternal();
            if (nullptr == p->getItem())
            {
                return;
            }
            Ogre::HlmsPbsDatablock* pbsDb = dynamic_cast<Ogre::HlmsPbsDatablock*>(p->getItem()->getSubItem(0)->getDatablock());
            if (nullptr != pbsDb)
            {
                this->lodApplyTextureSetupInternal(pbsDb);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PlanetTerraComponent::lodStart");
        // Uploaded: the CPU copy of the atlas is not needed any more
        this->lodAtlasData.clear();
        this->lodAtlasData.shrink_to_fit();

        const Ogre::Real finestQuad = this->lodRadius * Ogre::Math::HALF_PI / static_cast<Ogre::Real>(1 << this->lodMaxDepth) / static_cast<Ogre::Real>(LOD_QUADS);
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlanetTerraComponent] LOD started for '" + this->gameObjectPtr->getName() + "' radius=" + Ogre::StringConverter::toString(this->lodRadius) +
                                                                               " maxDepth=" + Ogre::StringConverter::toString(this->lodMaxDepth) + " finestQuad=" + Ogre::StringConverter::toString(finestQuad) + " m");
    }

    void PlanetTerraComponent::lodStop(void)
    {
        if (false == this->lodRunning)
        {
            return;
        }

        // PhysicsArtifact hull back into the world, LOD collision bodies away
        this->lodDestroyCollision(true);

        this->lodRunning = false;
        this->lodTextureMode = false;

        // Shore map of the planet ocean is only valid while the LOD runs
        this->shoreReset(true);

        PlanetTerra* p = this->planet;
        const bool goVisible = this->gameObjectPtr->isVisible();

        // enqueueAndWait: all chunk builds enqueued before are executed first (FIFO), so every
        // chunk Item is in lodRenderChunks when this runs.
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, p, goVisible]()
        {
            this->lodDestroyAllInternal();

            // Equirectangular blend map back for the 64x64 mesh, atlas away
            this->lodBindBlendTextureInternal(false);
            this->lodDestroyAtlasTextureInternal();

            if (nullptr != p && nullptr != p->getItem())
            {
                p->getItem()->setVisible(goVisible);

                Ogre::HlmsPbsDatablock* pbsDb = dynamic_cast<Ogre::HlmsPbsDatablock*>(p->getItem()->getSubItem(0)->getDatablock());
                if (nullptr != pbsDb)
                {
                    this->lodApplyTextureSetupInternal(pbsDb);
                }
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PlanetTerraComponent::lodStop");

        this->lodChunks.clear();
        this->lodSplitNodes.clear();
        this->lodDesiredLeaves.clear();
        this->lodDesiredSet.clear();
        this->lodRenderedKeys.clear();
        this->lodBatch = LodRenderBatch();
        this->lodCoarseHeights.clear();
        this->lodCoarseVisible = true;
        this->lodAtlasFaceSize = 0;
        this->lodAtlasData.clear();
        this->lodAtlasData.shrink_to_fit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlanetTerraComponent] LOD stopped for '" + this->gameObjectPtr->getName() + "'.");
    }

    void PlanetTerraComponent::lodInvalidateAll(void)
    {
        if (false == this->lodRunning)
        {
            return;
        }
        // All chunks become stale: they are rebuilt in place (old mesh stays visible until the new one is ready).
        this->lodRefreshHeightSource();
        ++this->lodHeightVersion;
        this->lodSelectionRequested = true;
    }

    // =========================================================================
    //  Craters (LOD height, moons): cells per cube face and size level
    // =========================================================================

    namespace
    {
        // Crater profile constants: rim reaches out to (1 + CRATER_RIM_WIDTH) * radius, nothing beyond.
        constexpr float CRATER_RIM_WIDTH = 0.7f;
        constexpr float CRATER_INFLUENCE = 1.0f + CRATER_RIM_WIDTH;
        constexpr float CRATER_RIM_STEEPNESS = 0.42f;
        constexpr float CRATER_SMOOTHNESS = 0.15f;
        // Smallest arc length per face parameter unit, relative to the face centre (equal-angle map incl. a bit beyond the edge).
        constexpr float CRATER_MIN_METRIC = 0.6f;
        constexpr int CRATER_MAX_LEVELS = 12;

        inline uint32_t craterMix(uint32_t h)
        {
            h ^= h >> 16;
            h *= 0x85ebca6bu;
            h ^= h >> 13;
            h *= 0xc2b2ae35u;
            h ^= h >> 16;
            return h;
        }

        inline float craterRandom(uint32_t& state)
        {
            state = craterMix(state + 0x9e3779b9u);
            return static_cast<float>(state >> 8) * (1.0f / 16777216.0f);
        }
    }

    Ogre::Real PlanetTerraComponent::lodCraterProfile(Ogre::Real x, Ogre::Real floorHeight, Ogre::Real peakHeight)
    {
        // Bowl (x^2 - 1) with a flat floor, raised rim falling off to 0 at CRATER_INFLUENCE, optional central peak.
        // x = distance / crater radius, result in units of the crater depth.
        if (x >= CRATER_INFLUENCE)
        {
            return 0.0f;
        }

        const Ogre::Real cavity = x * x - 1.0f;
        const Ogre::Real rimX = x - CRATER_INFLUENCE;
        const Ogre::Real rim = CRATER_RIM_STEEPNESS * rimX * rimX;

        // Polynomial smooth max (floor) and smooth min (rim)
        const Ogre::Real k = CRATER_SMOOTHNESS;
        Ogre::Real h = Ogre::Math::Clamp(0.5f + 0.5f * (cavity - floorHeight) / k, 0.0f, 1.0f);
        const Ogre::Real bowl = floorHeight + (cavity - floorHeight) * h + k * h * (1.0f - h);
        h = Ogre::Math::Clamp(0.5f + 0.5f * (rim - bowl) / k, 0.0f, 1.0f);
        Ogre::Real shape = rim + (bowl - rim) * h - k * h * (1.0f - h);

        if (peakHeight > 0.0f)
        {
            const Ogre::Real q = x / 0.3f;
            if (q < 1.0f)
            {
                const Ogre::Real w = 1.0f - q * q;
                shape += peakHeight * w * w;
            }
        }
        return shape;
    }

    void PlanetTerraComponent::lodCraterRefreshParams(void)
    {
        this->craterLevels.clear();
        this->craterMaxInfluence = 0.0f;
        this->craterMaxExtent = 0.0f;

        const Ogre::Real density = this->craterDensity->getReal();
        const Ogre::Real maxRadius = this->craterMaxRadius->getReal();
        const Ogre::Real minRadius = std::max(0.5f, std::min(this->craterMinRadius->getReal(), maxRadius));
        if (density <= 0.0f || this->lodRadius <= 0.0f || maxRadius <= 0.0f)
        {
            return;
        }

        this->craterDensityValue = Ogre::Math::Clamp(density, 0.0f, 1.0f);
        this->craterDepthValue = this->craterDepth->getReal();

        const unsigned int seedAttribute = this->craterSeed->getUInt();
        const uint32_t baseSeed = static_cast<uint32_t>(this->gameObjectPtr->getId() & 0xFFFFFFFFul);
        this->craterSeedValue = craterMix(baseSeed ^ craterMix(seedAttribute * 0x27d4eb2du + 0x165667b1u));

        // One level per halving of the radius. The cells tile a cube face exactly (integer count per edge),
        // the largest crater of a level reaches at most 0.6 cells, so 3x3 cells around a sample find every crater.
        const Ogre::Real faceMetres = this->lodRadius * Ogre::Math::PI * 0.25f; // arc length per face parameter unit at the face centre
        int previousCells = 0;
        Ogre::Real levelRadius = maxRadius;
        while (levelRadius >= minRadius * 0.999f && static_cast<int>(this->craterLevels.size()) < CRATER_MAX_LEVELS)
        {
            int cells = std::max(1, static_cast<int>(std::lround(2.0f * faceMetres * CRATER_MIN_METRIC / (CRATER_INFLUENCE * levelRadius))));
            cells = std::max(cells, previousCells + 1);
            if (cells > (1 << 20))
            {
                break;
            }
            previousCells = cells;

            CraterLevel level;
            level.cells = cells;
            level.cellSize = 2.0f / static_cast<Ogre::Real>(cells);
            level.maxRadius = level.cellSize * faceMetres * CRATER_MIN_METRIC / CRATER_INFLUENCE;
            this->craterLevels.push_back(level);
            levelRadius *= 0.5f;
        }

        const size_t levelCount = this->craterLevels.size();
        for (size_t i = 0u; i < levelCount; ++i)
        {
            // 1 = biggest level (shallower, flat floor, central peaks), 0 = smallest level (simple bowls)
            this->craterLevels[i].sizeFactor = levelCount > 1u ? 1.0f - static_cast<Ogre::Real>(i) / static_cast<Ogre::Real>(levelCount - 1u) : 1.0f;
        }
        if (levelCount > 0u)
        {
            this->craterMaxInfluence = this->craterLevels[0].maxRadius * CRATER_INFLUENCE;
            // Deepest bowls of all levels stacked (no point can be lower or higher than this sum)
            Ogre::Real extent = 0.0f;
            for (const CraterLevel& level : this->craterLevels)
            {
                extent += level.maxRadius * this->craterDepthValue * 1.2f * (1.0f - 0.25f * level.sizeFactor);
            }
            this->craterMaxExtent = extent + 1.0f;
        }
    }

    bool PlanetTerraComponent::lodCraterMakeInstance(int face, int levelIndex, int x, int y, Ogre::Real minRadius, CraterInstance& out, Ogre::Real& outS, Ogre::Real& outT) const
    {
        // Everything of a crater comes from the hash of its cell: the same crater for every sample, chunk and collision tile.
        const CraterLevel& level = this->craterLevels[static_cast<size_t>(levelIndex)];
        uint32_t state = craterMix(this->craterSeedValue ^ (static_cast<uint32_t>(x) * 0x8da6b343u) ^ (static_cast<uint32_t>(y) * 0xd8163841u) ^ (static_cast<uint32_t>(face * 32 + levelIndex) * 0xcb1ab31fu));
        // Small craters a bit rarer than big ones, so the big basins stay readable
        if (craterRandom(state) >= this->craterDensityValue * (0.6f + 0.4f * level.sizeFactor))
        {
            return false;
        }

        outS = -1.0f + (static_cast<Ogre::Real>(x) + craterRandom(state)) * level.cellSize;
        outT = -1.0f + (static_cast<Ogre::Real>(y) + craterRandom(state)) * level.cellSize;
        const Ogre::Real radius = level.maxRadius * (0.5f + 0.5f * craterRandom(state));
        if (radius < minRadius)
        {
            return false;
        }

        const Ogre::Real depthVariation = 0.75f + 0.45f * craterRandom(state);
        const Ogre::Real floorHeight = -0.9f + 0.5f * level.sizeFactor + 0.1f * craterRandom(state);
        const Ogre::Real peakRoll = craterRandom(state);
        const Ogre::Real peakVariation = craterRandom(state);

        out.radius = radius;
        out.influenceSq = radius * CRATER_INFLUENCE * radius * CRATER_INFLUENCE;
        // Big craters are relatively shallower (depth/diameter of real complex craters drops)
        out.depth = radius * this->craterDepthValue * depthVariation * (1.0f - 0.25f * level.sizeFactor);
        out.floorHeight = floorHeight;
        out.peakHeight = (level.sizeFactor > 0.6f && peakRoll < 0.75f) ? 0.25f + 0.2f * peakVariation : 0.0f;
        return true;
    }

    Ogre::Real PlanetTerraComponent::lodCraterContribution(const Ogre::Vector3& point, const CraterInstance& crater)
    {
        const Ogre::Real distanceSq = point.squaredDistance(crater.center);
        if (distanceSq >= crater.influenceSq)
        {
            return 0.0f;
        }
        return lodCraterProfile(std::sqrt(distanceSq) / crater.radius, crater.floorHeight, crater.peakHeight) * crater.depth;
    }

    Ogre::Real PlanetTerraComponent::lodCraterMinRadius(Ogre::Real quadMetres)
    {
        // Craters narrower than ~3 quads would only alias on that chunk level
        return quadMetres * 1.5f;
    }

    Ogre::Real PlanetTerraComponent::lodCraterHeight(const Ogre::Vector3& dir, Ogre::Real minRadius) const
    {
        if (true == this->craterLevels.empty())
        {
            return 0.0f;
        }

        const Ogre::Real faceMetres = this->lodRadius * Ogre::Math::PI * 0.25f;
        const Ogre::Real metricMetres = faceMetres * CRATER_MIN_METRIC;
        const Ogre::Vector3 point = dir * this->lodRadius;
        Ogre::Real height = 0.0f;

        // A crater belongs to the face its centre lies on. Near an edge the neighbour faces are asked too
        // (coordinates extended beyond the face), so craters run seamlessly over the cube edges.
        for (int face = 0; face < 6; ++face)
        {
            const Ogre::Real major = dir.dotProduct(LOD_FACE_AXIS[face]);
            if (major <= 1e-4f)
            {
                continue;
            }
            const Ogre::Real s = std::atan(dir.dotProduct(LOD_FACE_U[face]) / major) * (4.0f / Ogre::Math::PI);
            const Ogre::Real t = std::atan(dir.dotProduct(LOD_FACE_V[face]) / major) * (4.0f / Ogre::Math::PI);

            for (size_t levelIndex = 0u; levelIndex < this->craterLevels.size(); ++levelIndex)
            {
                const CraterLevel& level = this->craterLevels[levelIndex];
                if (level.maxRadius < minRadius)
                {
                    break;
                }
                const Ogre::Real margin = level.maxRadius * CRATER_INFLUENCE / metricMetres;
                if (std::fabs(s) > 1.0f + margin || std::fabs(t) > 1.0f + margin)
                {
                    continue;
                }

                const int cellX = static_cast<int>(std::floor((s + 1.0f) / level.cellSize));
                const int cellY = static_cast<int>(std::floor((t + 1.0f) / level.cellSize));
                for (int y = std::max(0, cellY - 1); y <= std::min(level.cells - 1, cellY + 1); ++y)
                {
                    for (int x = std::max(0, cellX - 1); x <= std::min(level.cells - 1, cellX + 1); ++x)
                    {
                        CraterInstance crater;
                        Ogre::Real cs = 0.0f;
                        Ogre::Real ct = 0.0f;
                        if (false == this->lodCraterMakeInstance(face, static_cast<int>(levelIndex), x, y, minRadius, crater, cs, ct))
                        {
                            continue;
                        }
                        // Conservative early out in face parameters before the exact distance
                        const Ogre::Real reach = crater.radius * CRATER_INFLUENCE / metricMetres;
                        if ((cs - s) * (cs - s) + (ct - t) * (ct - t) >= reach * reach)
                        {
                            continue;
                        }
                        crater.center = lodFaceToDirection(face, cs, ct) * this->lodRadius;
                        height += lodCraterContribution(point, crater);
                    }
                }
            }
        }
        return height;
    }

    void PlanetTerraComponent::lodCraterGather(const Ogre::Vector3* borderDirs, size_t borderCount, Ogre::Real minRadius, std::vector<CraterInstance>& outCraters) const
    {
        // All craters that can touch the region enclosed by borderDirs (a chunk or collision tile), in the same
        // order as lodCraterHeight visits them. The bounds of the region in face parameters come from its border.
        outCraters.clear();
        if (true == this->craterLevels.empty() || nullptr == borderDirs || 0u == borderCount)
        {
            return;
        }

        const Ogre::Real metricMetres = this->lodRadius * Ogre::Math::PI * 0.25f * CRATER_MIN_METRIC;

        for (int face = 0; face < 6; ++face)
        {
            Ogre::Real minS = std::numeric_limits<Ogre::Real>::max();
            Ogre::Real maxS = -std::numeric_limits<Ogre::Real>::max();
            Ogre::Real minT = std::numeric_limits<Ogre::Real>::max();
            Ogre::Real maxT = -std::numeric_limits<Ogre::Real>::max();
            bool any = false;
            for (size_t i = 0u; i < borderCount; ++i)
            {
                const Ogre::Vector3& dir = borderDirs[i];
                const Ogre::Real major = dir.dotProduct(LOD_FACE_AXIS[face]);
                if (major <= 1e-4f)
                {
                    continue;
                }
                const Ogre::Real s = std::atan(dir.dotProduct(LOD_FACE_U[face]) / major) * (4.0f / Ogre::Math::PI);
                const Ogre::Real t = std::atan(dir.dotProduct(LOD_FACE_V[face]) / major) * (4.0f / Ogre::Math::PI);
                minS = std::min(minS, s);
                maxS = std::max(maxS, s);
                minT = std::min(minT, t);
                maxT = std::max(maxT, t);
                any = true;
            }
            if (false == any)
            {
                continue;
            }

            for (size_t levelIndex = 0u; levelIndex < this->craterLevels.size(); ++levelIndex)
            {
                const CraterLevel& level = this->craterLevels[levelIndex];
                if (level.maxRadius < minRadius)
                {
                    break;
                }
                const Ogre::Real margin = level.maxRadius * CRATER_INFLUENCE / metricMetres;
                if (minS > 1.0f + margin || maxS < -1.0f - margin || minT > 1.0f + margin || maxT < -1.0f - margin)
                {
                    continue;
                }

                const int x0 = std::max(0, static_cast<int>(std::floor((minS - margin + 1.0f) / level.cellSize)));
                const int x1 = std::min(level.cells - 1, static_cast<int>(std::floor((maxS + margin + 1.0f) / level.cellSize)));
                const int y0 = std::max(0, static_cast<int>(std::floor((minT - margin + 1.0f) / level.cellSize)));
                const int y1 = std::min(level.cells - 1, static_cast<int>(std::floor((maxT + margin + 1.0f) / level.cellSize)));
                for (int y = y0; y <= y1; ++y)
                {
                    for (int x = x0; x <= x1; ++x)
                    {
                        CraterInstance crater;
                        Ogre::Real cs = 0.0f;
                        Ogre::Real ct = 0.0f;
                        if (false == this->lodCraterMakeInstance(face, static_cast<int>(levelIndex), x, y, minRadius, crater, cs, ct))
                        {
                            continue;
                        }
                        const Ogre::Real reach = crater.radius * CRATER_INFLUENCE / metricMetres;
                        if (cs + reach < minS || cs - reach > maxS || ct + reach < minT || ct - reach > maxT)
                        {
                            continue;
                        }
                        crater.center = lodFaceToDirection(face, cs, ct) * this->lodRadius;
                        outCraters.push_back(crater);
                    }
                }
            }
        }
    }

    Ogre::Real PlanetTerraComponent::lodCraterHeightFromList(const Ogre::Vector3& dir, const std::vector<CraterInstance>& craters) const
    {
        const Ogre::Vector3 point = dir * this->lodRadius;
        Ogre::Real height = 0.0f;
        for (const CraterInstance& crater : craters)
        {
            height += lodCraterContribution(point, crater);
        }
        return height;
    }

    // =========================================================================
    //  Canyons (LOD height): branching canyon network, stepped walls, mesa terraces
    // =========================================================================

    namespace
    {
        // Lowest frequency (regions) relative to the canyon scale
        constexpr float CANYON_REGION_FACTOR = 0.25f;
        // Domain warp: makes the zero lines of the noise meander like eroded canyons
        constexpr float CANYON_WARP_FREQUENCY = 0.5f;
        constexpr float CANYON_WARP_STRENGTH = 0.6f;
        // Side canyons: second, finer noise; its zero lines branch off the main canyons. Narrower than the main canyons
        // and they run out with the distance to the next main canyon (tributaries instead of a second network).
        constexpr float CANYON_BRANCH_FREQUENCY = 2.03f;
        constexpr float CANYON_BRANCH_WIDTH = 0.7f;
        constexpr float CANYON_BRANCH_FADE = 0.2f;
        // Soft border of a canyon region in noise units
        constexpr float CANYON_REGION_SOFTNESS = 0.08f;
        // Share of the canyon (from the centre line) that is flat floor
        constexpr float CANYON_FLOOR_SHARE = 0.3f;
        // Perlin noise: value near a zero line ~ distance in noise units * this factor
        constexpr float CANYON_NOISE_SLOPE = 1.1f;

        inline Ogre::Real canyonSmoothstep(Ogre::Real edge0, Ogre::Real edge1, Ogre::Real x)
        {
            const Ogre::Real t = Ogre::Math::Clamp((x - edge0) / std::max(0.0001f, edge1 - edge0), 0.0f, 1.0f);
            return t * t * (3.0f - 2.0f * t);
        }
    }

    void PlanetTerraComponent::lodCanyonRefreshParams(void)
    {
        this->canyonActive = false;

        const Ogre::Real coverage = Ogre::Math::Clamp(this->canyonCoverage->getReal(), 0.0f, 1.0f);
        const Ogre::Real scale = std::max(20.0f, this->canyonScale->getReal());
        const Ogre::Real width = std::max(2.0f, this->canyonWidth->getReal());
        const Ogre::Real depth = std::max(0.0f, this->canyonDepth->getReal());
        const Ogre::Real mesaStep = std::max(0.0f, this->mesaStepHeight->getReal());
        if (coverage <= 0.0f || this->lodRadius <= 0.0f || (depth <= 0.0f && mesaStep <= 0.0f))
        {
            return;
        }

        // Perlin noise lies roughly in -0.7..0.7: coverage 0 -> threshold above everything, 1 -> below everything
        this->canyonRegionThreshold = 0.7f - 1.4f * coverage;
        this->canyonInvScale = 1.0f / scale;
        this->canyonHalfWidthNoise = CANYON_NOISE_SLOPE * 0.5f * width / scale;
        this->canyonDepthValue = depth;
        this->canyonStepsValue = static_cast<int>(this->canyonTerraceSteps->getUInt());
        this->canyonSharpnessValue = Ogre::Math::Clamp(this->canyonTerraceSharpness->getReal(), 0.0f, 0.95f);
        this->mesaStepValue = mesaStep;

        // Seed: offset into the noise lattice (the permutation is shared with the detail noise)
        const uint32_t baseSeed = static_cast<uint32_t>(this->gameObjectPtr->getId() & 0xFFFFFFFFul);
        uint32_t state = craterMix(baseSeed ^ craterMix(this->canyonSeed->getUInt() * 0x2545f491u + 0x51ed270bu));
        const Ogre::Real ox = 31.0f + 97.0f * craterRandom(state);
        const Ogre::Real oy = 31.0f + 97.0f * craterRandom(state);
        const Ogre::Real oz = 31.0f + 97.0f * craterRandom(state);
        this->canyonSeedOffset = Ogre::Vector3(ox, oy, oz);
        this->canyonActive = true;
    }

    Ogre::Real PlanetTerraComponent::lodTerrace(Ogre::Real value, Ogre::Real stepSize, Ogre::Real sharpness)
    {
        if (stepSize <= 0.0f)
        {
            return value;
        }
        // Flat part of every step = sharpness, then a smooth rise to the next step (continuous, no cliffs of zero width)
        const Ogre::Real k = value / stepSize;
        const Ogre::Real stepIndex = std::floor(k);
        const Ogre::Real fraction = k - stepIndex;
        return (stepIndex + canyonSmoothstep(sharpness, 1.0f, fraction)) * stepSize;
    }

    void PlanetTerraComponent::lodCanyonField(const Ogre::Vector3& dir, CanyonSample& out) const
    {
        out = CanyonSample();
        Ogre::Real& outRegion = out.region;
        Ogre::Real& outCarve = out.carve;
        if (false == this->canyonActive)
        {
            return;
        }

        // Metres on the sphere / canyon scale. 3D noise lattice: no seam anywhere on the planet.
        const Ogre::Vector3 p = dir * (this->lodRadius * this->canyonInvScale) + this->canyonSeedOffset;

        // Canyon regions: big patches of the planet (low frequency), everything else stays untouched
        const Ogre::Vector3 pr = p * CANYON_REGION_FACTOR;
        const Ogre::Real regionNoise = this->lodNoise3D(pr.x - 7.13f, pr.y + 3.71f, pr.z + 11.9f);
        outRegion = canyonSmoothstep(this->canyonRegionThreshold - CANYON_REGION_SOFTNESS, this->canyonRegionThreshold + CANYON_REGION_SOFTNESS, regionNoise);
        if (outRegion <= 0.0f || this->canyonDepthValue <= 0.0f)
        {
            return;
        }

        // Domain warp: meandering canyons instead of the round blobs of plain noise
        const Ogre::Vector3 pw = p * CANYON_WARP_FREQUENCY;
        const Ogre::Vector3 warp(this->lodNoise3D(pw.x + 5.2f, pw.y + 1.3f, pw.z - 2.7f), this->lodNoise3D(pw.x - 9.4f, pw.y + 7.1f, pw.z + 4.4f), this->lodNoise3D(pw.x + 2.8f, pw.y - 6.6f, pw.z + 8.3f));
        const Ogre::Vector3 q = p + warp * CANYON_WARP_STRENGTH;

        // Canyons follow the zero lines of the noise (inverted ridged noise): main canyons + finer side canyons that branch off
        // x = distance to the centre line / half width (1 = rim)
        const Ogre::Real mainX = std::fabs(this->lodNoise3D(q.x, q.y, q.z)) / this->canyonHalfWidthNoise;
        const Ogre::Vector3 qb = q * CANYON_BRANCH_FREQUENCY;
        const Ogre::Real sideNoise = std::fabs(this->lodNoise3D(qb.x + 13.7f, qb.y - 4.9f, qb.z + 21.3f));
        const Ogre::Real sideX = sideNoise / (CANYON_BRANCH_FREQUENCY * CANYON_BRANCH_WIDTH * this->canyonHalfWidthNoise) + std::max(0.0f, mainX - 1.0f) * CANYON_BRANCH_FADE;
        const Ogre::Real x = std::min(mainX, sideX);
        out.rimX = x;
        if (x >= 1.0f)
        {
            return;
        }

        // Wall: 1 at the edge of the flat floor, 0 at the rim
        const Ogre::Real wall = 1.0f - Ogre::Math::Clamp((x - CANYON_FLOOR_SHARE) / (1.0f - CANYON_FLOOR_SHARE), 0.0f, 1.0f);
        out.wall = wall;
        if (this->canyonStepsValue > 0)
        {
            // Stepped walls: flat benches with steep risers in between
            outCarve = lodTerrace(wall, 1.0f / static_cast<Ogre::Real>(this->canyonStepsValue), this->canyonSharpnessValue);
        }
        else
        {
            outCarve = canyonSmoothstep(0.0f, 1.0f, wall);
        }
    }

    Ogre::Real PlanetTerraComponent::lodCanyonApply(const Ogre::Vector3& dir, Ogre::Real coarseHeight) const
    {
        if (false == this->canyonActive)
        {
            return coarseHeight;
        }

        CanyonSample sample;
        this->lodCanyonField(dir, sample);
        const Ogre::Real region = sample.region;
        const Ogre::Real carve = sample.carve;
        if (region <= 0.0f)
        {
            return coarseHeight;
        }

        Ogre::Real height = coarseHeight;
        if (this->mesaStepValue > 0.0f)
        {
            // Mesas: the planet shape in steps, faded in at the region border
            height += (lodTerrace(coarseHeight, this->mesaStepValue, this->canyonSharpnessValue) - coarseHeight) * region;
        }
        return height - this->canyonDepthValue * carve * region;
    }

    Ogre::Real PlanetTerraComponent::getCanyonMask(const Ogre::Vector3& dirLocal) const
    {
        if (false == this->lodRunning || false == this->canyonActive || dirLocal.squaredLength() < 1e-12f)
        {
            return 0.0f;
        }
        CanyonSample sample;
        this->lodCanyonField(dirLocal.normalisedCopy(), sample);
        return sample.carve * sample.region;
    }

    bool PlanetTerraComponent::getCanyonSample(const Ogre::Vector3& dirLocal, Ogre::Real& outRegion, Ogre::Real& outWall, Ogre::Real& outRimDistance) const
    {
        outRegion = 0.0f;
        outWall = 0.0f;
        outRimDistance = 1000.0f;
        if (false == this->lodRunning || false == this->canyonActive || dirLocal.squaredLength() < 1e-12f)
        {
            return false;
        }
        CanyonSample sample;
        this->lodCanyonField(dirLocal.normalisedCopy(), sample);
        outRegion = sample.region;
        outWall = sample.wall;
        outRimDistance = sample.rimX;
        return true;
    }

    void PlanetTerraComponent::lodCanyonPaintAtlas(int faceSize, int atlasWidth)
    {
        if (false == this->canyonActive || faceSize <= 0 || true == this->lodAtlasData.empty())
        {
            return;
        }

        // Blend channels: R dirt, G grass, B sand, A rock (like ProceduralPlanetComponent autoPaint)
        const Ogre::Real dirt[4] = {1.0f, 0.0f, 0.0f, 0.0f};
        const Ogre::Real sand[4] = {0.0f, 0.0f, 1.0f, 0.0f};
        const Ogre::Real rock[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        const int steps = this->canyonStepsValue;
        const Ogre::Real sharpness = this->canyonSharpnessValue;
        const Ogre::Real mesaStep = this->mesaStepValue;
        const int tile = faceSize + 2;

        // Riser share of a step fraction (the part that rises after the flat bench)
        auto riserOf = [sharpness](Ogre::Real fraction) -> Ogre::Real
        {
            return canyonSmoothstep(sharpness - 0.08f, sharpness + 0.04f, fraction);
        };

        // One worker per cube face: every face writes only its own tile of the atlas
        auto paintFace = [&](int face)
        {
            const int tileX = face % 3;
            const int tileY = face / 3;
            for (int y = 0; y < tile; ++y)
            {
                const Ogre::Real t = (static_cast<Ogre::Real>(y - 1) + 0.5f) / static_cast<Ogre::Real>(faceSize) * 2.0f - 1.0f;
                for (int x = 0; x < tile; ++x)
                {
                    const Ogre::Real s = (static_cast<Ogre::Real>(x - 1) + 0.5f) / static_cast<Ogre::Real>(faceSize) * 2.0f - 1.0f;
                    const Ogre::Vector3 dir = lodFaceToDirection(face, s, t);
                    CanyonSample sample;
                    this->lodCanyonField(dir, sample);
                    if (sample.region <= 0.0f)
                    {
                        continue;
                    }

                    uint8_t* texel = &this->lodAtlasData[(static_cast<size_t>(tileY * tile + y) * static_cast<size_t>(atlasWidth) + static_cast<size_t>(tileX * tile + x)) * 4u];
                    Ogre::Real weights[4];
                    for (int channel = 0; channel < 4; ++channel)
                    {
                        weights[channel] = static_cast<Ogre::Real>(texel[channel]) / 255.0f;
                    }

                    // Mesa terraces: rock bands on the risers of the stepped planet shape (strata look on the hills)
                    if (mesaStep > 0.0f)
                    {
                        const Ogre::Real k = this->lodCoarseHeight(dir) / mesaStep;
                        const Ogre::Real amount = riserOf(k - std::floor(k)) * sample.region;
                        for (int channel = 0; channel < 4; ++channel)
                        {
                            weights[channel] += (rock[channel] - weights[channel]) * amount;
                        }
                    }

                    // Canyon: sand on the floor, rock on the risers of the walls, benches alternate dirt and sand (layers)
                    if (sample.rimX < 1.0f && this->canyonDepthValue > 0.0f)
                    {
                        Ogre::Real target[4];
                        if (sample.wall >= 1.0f)
                        {
                            std::copy(sand, sand + 4, target);
                        }
                        else if (steps > 0)
                        {
                            const Ogre::Real k = sample.wall * static_cast<Ogre::Real>(steps);
                            const Ogre::Real stepIndex = std::floor(k);
                            const Ogre::Real riser = riserOf(k - stepIndex);
                            const Ogre::Real* bench = 0 == (static_cast<int>(stepIndex) & 1) ? dirt : sand;
                            for (int channel = 0; channel < 4; ++channel)
                            {
                                target[channel] = bench[channel] + (rock[channel] - bench[channel]) * riser;
                            }
                        }
                        else
                        {
                            std::copy(rock, rock + 4, target);
                        }
                        // Soft towards the rim, the terrain around the canyon keeps its own paint
                        const Ogre::Real amount = (1.0f - canyonSmoothstep(0.85f, 1.0f, sample.rimX)) * sample.region;
                        for (int channel = 0; channel < 4; ++channel)
                        {
                            weights[channel] += (target[channel] - weights[channel]) * amount;
                        }
                    }

                    for (int channel = 0; channel < 4; ++channel)
                    {
                        texel[channel] = static_cast<uint8_t>(Ogre::Math::Clamp(weights[channel] * 255.0f + 0.5f, 0.0f, 255.0f));
                    }
                }
            }
        };

        std::vector<std::thread> workers;
        workers.reserve(5u);
        for (int face = 1; face < 6; ++face)
        {
            workers.emplace_back(paintFace, face);
        }
        paintFace(0);
        for (std::thread& worker : workers)
        {
            worker.join();
        }
    }

    void PlanetTerraComponent::lodSelectNode(int face, int level, int x, int y, const Ogre::Vector3& cameraLocal, std::vector<std::pair<Ogre::Real, uint64_t>>& outLeaves, std::unordered_set<uint64_t>& outSplit) const
    {
        const int n = 1 << level;
        const Ogre::Real invN = 1.0f / static_cast<Ogre::Real>(n);
        const Ogre::Real sc = -1.0f + (2.0f * static_cast<Ogre::Real>(x) + 1.0f) * invN;
        const Ogre::Real tc = -1.0f + (2.0f * static_cast<Ogre::Real>(y) + 1.0f) * invN;

        const Ogre::Vector3 dir = lodFaceToDirection(face, sc, tc);
        const Ogre::Vector3 center = dir * (this->lodRadius + this->lodCoarseHeight(dir));
        const Ogre::Real edge = this->lodRadius * Ogre::Math::HALF_PI * invN;
        const Ogre::Real distance = std::max(0.0f, cameraLocal.distance(center) - edge * 0.75f);

        const uint64_t key = lodMakeKey(face, level, x, y);

        // Hysteresis: a node that is split stays split a bit longer, so nothing flickers at the border
        const bool wasSplit = this->lodSplitNodes.find(key) != this->lodSplitNodes.end();
        const Ogre::Real threshold = std::max(1.0f, this->lodSplitFactor->getReal()) * edge * (true == wasSplit ? 1.25f : 1.0f);

        if (level < this->lodMaxDepth && distance < threshold)
        {
            outSplit.insert(key);
            this->lodSelectNode(face, level + 1, 2 * x, 2 * y, cameraLocal, outLeaves, outSplit);
            this->lodSelectNode(face, level + 1, 2 * x + 1, 2 * y, cameraLocal, outLeaves, outSplit);
            this->lodSelectNode(face, level + 1, 2 * x, 2 * y + 1, cameraLocal, outLeaves, outSplit);
            this->lodSelectNode(face, level + 1, 2 * x + 1, 2 * y + 1, cameraLocal, outLeaves, outSplit);
        }
        else
        {
            outLeaves.emplace_back(distance, key);
        }
    }

    bool PlanetTerraComponent::lodIsReady(uint64_t key) const
    {
        const auto it = this->lodChunks.find(key);
        return it != this->lodChunks.end() && nullptr != it->second.current && true == it->second.current->ready.load(std::memory_order_acquire);
    }

    bool PlanetTerraComponent::lodCover(uint64_t key, std::vector<uint64_t>& outRender) const
    {
        // Returns true if the area of 'key' is fully covered by ready chunks (added to outRender).
        // Missing fine chunks fall back to their nearest ready ancestor, so there are never holes:
        // the old (coarser) chunk stays visible until all its children are built, and on merge the
        // children stay until the parent is built.
        int face, level, x, y;
        lodSplitKey(key, face, level, x, y);

        if (this->lodSplitNodes.find(key) == this->lodSplitNodes.end())
        {
            // Desired leaf
            if (true == this->lodIsReady(key))
            {
                outRender.push_back(key);
                return true;
            }
            if (level < this->lodMaxDepth)
            {
                const uint64_t children[4] = {lodMakeKey(face, level + 1, 2 * x, 2 * y), lodMakeKey(face, level + 1, 2 * x + 1, 2 * y), lodMakeKey(face, level + 1, 2 * x, 2 * y + 1), lodMakeKey(face, level + 1, 2 * x + 1, 2 * y + 1)};
                if (true == this->lodIsReady(children[0]) && true == this->lodIsReady(children[1]) && true == this->lodIsReady(children[2]) && true == this->lodIsReady(children[3]))
                {
                    outRender.insert(outRender.end(), children, children + 4);
                    return true;
                }
            }
            return false;
        }

        const size_t mark = outRender.size();
        bool allCovered = true;
        allCovered = this->lodCover(lodMakeKey(face, level + 1, 2 * x, 2 * y), outRender) && allCovered;
        allCovered = this->lodCover(lodMakeKey(face, level + 1, 2 * x + 1, 2 * y), outRender) && allCovered;
        allCovered = this->lodCover(lodMakeKey(face, level + 1, 2 * x, 2 * y + 1), outRender) && allCovered;
        allCovered = this->lodCover(lodMakeKey(face, level + 1, 2 * x + 1, 2 * y + 1), outRender) && allCovered;
        if (true == allCovered)
        {
            return true;
        }

        outRender.resize(mark);
        if (true == this->lodIsReady(key))
        {
            outRender.push_back(key);
            return true;
        }
        return false;
    }

    void PlanetTerraComponent::lodBuildChunkData(uint64_t key, float*& outVertices, size_t& outVertexCount, Ogre::uint16*& outIndices, size_t& outIndexCount, Ogre::Aabb& outAabb) const
    {
        int face, level, x, y;
        lodSplitKey(key, face, level, x, y);

        const Ogre::Real radius = this->lodRadius;
        const int n = 1 << level;
        const Ogre::Real s0 = -1.0f + 2.0f * static_cast<Ogre::Real>(x) / static_cast<Ogre::Real>(n);
        const Ogre::Real t0 = -1.0f + 2.0f * static_cast<Ogre::Real>(y) / static_cast<Ogre::Real>(n);
        const Ogre::Real ds = 2.0f / static_cast<Ogre::Real>(n) / static_cast<Ogre::Real>(LOD_QUADS);
        const Ogre::Real quadMetres = radius * Ogre::Math::HALF_PI / static_cast<Ogre::Real>(n) / static_cast<Ogre::Real>(LOD_QUADS);

        // Skirt: border ring pulled down, hides the cracks between neighbours of different levels
        // Craters narrower than ~3 quads are left out on this level (they would only alias). A finer neighbour
        // shows them, so the skirt also covers the depth of the left out craters.
        const Ogre::Real chunkCraterMinRadius = lodCraterMinRadius(quadMetres);
        const Ogre::Real craterSkirt = true == this->craterLevels.empty() ? 0.0f : chunkCraterMinRadius * this->craterDepthValue * 2.0f;
        // Canyon walls are steep: an edge of a coarse neighbour can miss a whole wall, so the skirt reaches down to the canyon floor
        // (only where canyon walls can be between the samples, i.e. the canyon is not much wider than a few quads of this level).
        const Ogre::Real canyonSkirt = false == this->canyonActive ? 0.0f : this->canyonDepthValue * std::min(1.0f, quadMetres * 4.0f * this->canyonInvScale / std::max(0.0001f, this->canyonHalfWidthNoise));
        const Ogre::Real skirtDepth = std::max(1.0f, quadMetres * 3.0f + std::fabs(this->lodDetailAmplitude->getReal()) * 2.0f + craterSkirt + canyonSkirt);

        // Texture tiling: near chunks use 'Texture Tile Size'. Chunks with a longer edge than 'Texture Detail Distance'
        // (= far away, coarse levels) double the tile size per level, so no fine tiling grid shows from a distance.
        // Power of two keeps the tiles of neighbouring levels aligned (one coarse tile = 2^k fine tiles).
        Ogre::Real tileSize = std::max(0.1f, this->lodTextureTileSize->getReal());
        const Ogre::Real chunkEdge = radius * Ogre::Math::HALF_PI / static_cast<Ogre::Real>(n);
        const Ogre::Real detailDistance = std::max(1.0f, this->lodTextureDetailDistance->getReal());
        if (chunkEdge > detailDistance)
        {
            tileSize *= std::exp2(std::ceil(std::log2(chunkEdge / detailDistance)));
        }
        const Ogre::Real uv1Scale = Ogre::Math::PI * 0.25f * radius / tileSize; // face parameter -> tiles

        // Positions with one extra ring around the chunk, so the normals at the border use the
        // neighbour heights (same normals as the neighbour chunk -> no lighting seams).
        const size_t gridCount = static_cast<size_t>(LOD_GRID) * static_cast<size_t>(LOD_GRID);
        std::vector<Ogre::Vector3> positions(gridCount);
        std::vector<Ogre::Vector3> dirs(gridCount);
        std::vector<float> heights(gridCount);
        std::vector<Ogre::Vector3> borderDirs;
        borderDirs.reserve(4u * static_cast<size_t>(LOD_GRID));
        for (int j = -1; j <= LOD_QUADS + 1; ++j)
        {
            for (int i = -1; i <= LOD_QUADS + 1; ++i)
            {
                const Ogre::Real s = s0 + static_cast<Ogre::Real>(i) * ds;
                const Ogre::Real t = t0 + static_cast<Ogre::Real>(j) * ds;
                const size_t g = static_cast<size_t>(j + 1) * static_cast<size_t>(LOD_GRID) + static_cast<size_t>(i + 1);
                dirs[g] = lodFaceToDirection(face, s, t);
                if (-1 == i || -1 == j || LOD_QUADS + 1 == i || LOD_QUADS + 1 == j)
                {
                    borderDirs.push_back(dirs[g]);
                }
            }
        }

        // Craters touching this chunk, collected once (instead of searching the crater cells per vertex)
        std::vector<CraterInstance> craters;
        this->lodCraterGather(borderDirs.data(), borderDirs.size(), chunkCraterMinRadius, craters);

        // City flatten areas, loaded once per chunk
        const std::shared_ptr<const CityOccupancyGrid> flattenGrid = std::atomic_load(&this->cityOccupancy);

        for (size_t g = 0u; g < gridCount; ++g)
        {
            const Ogre::Vector3& dir = dirs[g];
            const Ogre::Real h = this->lodApplyCityFlatten(flattenGrid.get(), dir, this->lodCanyonApply(dir, this->lodCoarseHeight(dir)) + this->lodDetailHeight(dir) + this->lodCraterHeightFromList(dir, craters));
            heights[g] = h;
            positions[g] = dir * (radius + h);
        }
        auto gi = [](int i, int j) -> size_t
        {
            return static_cast<size_t>(j + 1) * static_cast<size_t>(LOD_GRID) + static_cast<size_t>(i + 1);
        };

        const size_t innerCount = static_cast<size_t>(LOD_VERTS) * static_cast<size_t>(LOD_VERTS);
        std::vector<Ogre::Vector2> uv0(innerCount);
        if (this->lodAtlasFaceSize > 0)
        {
            // UV0 into the cube face blend atlas: straight per face, no pole, no seam
            for (int j = 0; j <= LOD_QUADS; ++j)
            {
                for (int i = 0; i <= LOD_QUADS; ++i)
                {
                    uv0[static_cast<size_t>(j) * LOD_VERTS + static_cast<size_t>(i)] = this->lodAtlasUv(face, s0 + static_cast<Ogre::Real>(i) * ds, t0 + static_cast<Ogre::Real>(j) * ds);
                }
            }
        }
        else
        {
            // No blend map: equirectangular UV0 as PlanetTerra. A chunk that
            // crosses the u = 0/1 seam gets u + 1 on the low side, the blend texture wraps.
            Ogre::Real minU = 2.0f;
            Ogre::Real maxU = -1.0f;
            for (int j = 0; j <= LOD_QUADS; ++j)
            {
                for (int i = 0; i <= LOD_QUADS; ++i)
                {
                    const Ogre::Vector3& d = dirs[gi(i, j)];
                    Ogre::Real u = std::atan2(d.z, d.x) / Ogre::Math::TWO_PI;
                    if (u < 0.0f)
                    {
                        u += 1.0f;
                    }
                    const Ogre::Real v = std::acos(Ogre::Math::Clamp(d.y, -1.0f, 1.0f)) / Ogre::Math::PI;
                    uv0[static_cast<size_t>(j) * LOD_VERTS + static_cast<size_t>(i)] = Ogre::Vector2(u, v);
                    minU = std::min(minU, u);
                    maxU = std::max(maxU, u);
                }
            }
            if (maxU - minU > 0.5f)
            {
                for (Ogre::Vector2& uv : uv0)
                {
                    if (uv.x < 0.5f)
                    {
                        uv.x += 1.0f;
                    }
                }
            }
        }

        const size_t skirtCount = 4u * static_cast<size_t>(LOD_VERTS);
        outVertexCount = innerCount + skirtCount;
        outVertices = reinterpret_cast<float*>(OGRE_MALLOC_SIMD(outVertexCount * LOD_FLOATS_PER_VERTEX * sizeof(float), Ogre::MEMCATEGORY_GEOMETRY));

        Ogre::Vector3 minPos(std::numeric_limits<Ogre::Real>::max());
        Ogre::Vector3 maxPos(-std::numeric_limits<Ogre::Real>::max());

        auto writeVertex = [&](size_t index, const Ogre::Vector3& position, const Ogre::Vector3& normal, const Ogre::Vector4& tangent, const Ogre::Vector2& uvA, const Ogre::Vector2& uvB)
        {
            float* o = outVertices + index * LOD_FLOATS_PER_VERTEX;
            o[0] = position.x;
            o[1] = position.y;
            o[2] = position.z;
            o[3] = normal.x;
            o[4] = normal.y;
            o[5] = normal.z;
            o[6] = tangent.x;
            o[7] = tangent.y;
            o[8] = tangent.z;
            o[9] = tangent.w;
            o[10] = uvA.x;
            o[11] = uvA.y;
            o[12] = uvB.x;
            o[13] = uvB.y;
            minPos.makeFloor(position);
            maxPos.makeCeil(position);
        };

        std::vector<Ogre::Vector3> innerNormals(innerCount);
        std::vector<Ogre::Vector4> innerTangents(innerCount);
        std::vector<Ogre::Vector2> innerUv1(innerCount);

        for (int j = 0; j <= LOD_QUADS; ++j)
        {
            for (int i = 0; i <= LOD_QUADS; ++i)
            {
                const size_t index = static_cast<size_t>(j) * LOD_VERTS + static_cast<size_t>(i);
                const Ogre::Vector3& position = positions[gi(i, j)];

                // Central differences: along s (= +U, = +uv1.x) and along t (= +V, = +uv1.y)
                const Ogre::Vector3 alongS = positions[gi(i + 1, j)] - positions[gi(i - 1, j)];
                const Ogre::Vector3 alongT = positions[gi(i, j + 1)] - positions[gi(i, j - 1)];

                Ogre::Vector3 normal = alongS.crossProduct(alongT);
                if (normal.squaredLength() < 1e-12f)
                {
                    normal = dirs[gi(i, j)];
                }
                normal.normalise();

                Ogre::Vector3 tangent = alongS - normal * normal.dotProduct(alongS);
                if (tangent.squaredLength() < 1e-12f)
                {
                    tangent = normal.perpendicular();
                }
                tangent.normalise();
                // Same handedness rule as PlanetTerra::recalculateTangents
                const Ogre::Real hand = (normal.crossProduct(tangent).dotProduct(alongT) < 0.0f) ? -1.0f : 1.0f;

                const Ogre::Real s = s0 + static_cast<Ogre::Real>(i) * ds;
                const Ogre::Real t = t0 + static_cast<Ogre::Real>(j) * ds;
                const Ogre::Vector2 uv1(s * uv1Scale, t * uv1Scale);

                innerNormals[index] = normal;
                innerTangents[index] = Ogre::Vector4(tangent.x, tangent.y, tangent.z, hand);
                innerUv1[index] = uv1;

                writeVertex(index, position, normal, innerTangents[index], uv0[index], uv1);
            }
        }

        // Skirt vertices: bottom (j = 0), top (j = 32), left (i = 0), right (i = 32), each 33 vertices.
        auto innerIndex = [](int edge, int k) -> size_t
        {
            switch (edge)
            {
            case 0:
                return static_cast<size_t>(k);
            case 1:
                return static_cast<size_t>(LOD_QUADS) * LOD_VERTS + static_cast<size_t>(k);
            case 2:
                return static_cast<size_t>(k) * LOD_VERTS;
            default:
                return static_cast<size_t>(k) * LOD_VERTS + static_cast<size_t>(LOD_QUADS);
            }
        };
        for (int edge = 0; edge < 4; ++edge)
        {
            for (int k = 0; k <= LOD_QUADS; ++k)
            {
                const size_t src = innerIndex(edge, k);
                const int i = static_cast<int>(src % LOD_VERTS);
                const int j = static_cast<int>(src / LOD_VERTS);
                const size_t g = gi(i, j);
                const Ogre::Vector3 position = dirs[g] * (radius + heights[g] - skirtDepth);
                const size_t dst = innerCount + static_cast<size_t>(edge) * LOD_VERTS + static_cast<size_t>(k);
                writeVertex(dst, position, innerNormals[src], innerTangents[src], uv0[src], innerUv1[src]);
            }
        }

        // Cave entrances touching this chunk: their quads are left out
        std::vector<const SurfaceHole*> holes;
        this->lodGatherHoles(lodFaceToDirection(face, s0 + ds * static_cast<Ogre::Real>(LOD_QUADS) * 0.5f, t0 + ds * static_cast<Ogre::Real>(LOD_QUADS) * 0.5f), chunkEdge * 0.75f / radius, holes);

        // Indices (16 bit, 1221 vertices)
        outIndexCount = static_cast<size_t>(LOD_QUADS) * LOD_QUADS * 6u + 4u * static_cast<size_t>(LOD_QUADS) * 6u;
        outIndices = reinterpret_cast<Ogre::uint16*>(OGRE_MALLOC_SIMD(outIndexCount * sizeof(Ogre::uint16), Ogre::MEMCATEGORY_GEOMETRY));
        size_t w = 0u;
        for (int j = 0; j < LOD_QUADS; ++j)
        {
            for (int i = 0; i < LOD_QUADS; ++i)
            {
                if (false == holes.empty() && true == this->lodQuadInHoles(holes, dirs[gi(i, j)], dirs[gi(i + 1, j)], dirs[gi(i, j + 1)], dirs[gi(i + 1, j + 1)]))
                {
                    continue;
                }
                const Ogre::uint16 a = static_cast<Ogre::uint16>(j * LOD_VERTS + i);
                const Ogre::uint16 b = static_cast<Ogre::uint16>(j * LOD_VERTS + i + 1);
                const Ogre::uint16 c = static_cast<Ogre::uint16>((j + 1) * LOD_VERTS + i);
                const Ogre::uint16 d = static_cast<Ogre::uint16>((j + 1) * LOD_VERTS + i + 1);
                // (b - a) x (c - a) = U x V = outward -> CCW from outside
                outIndices[w++] = a;
                outIndices[w++] = b;
                outIndices[w++] = c;
                outIndices[w++] = b;
                outIndices[w++] = d;
                outIndices[w++] = c;
            }
        }
        for (int edge = 0; edge < 4; ++edge)
        {
            // Bottom and right face outward with (a, a', b)(b, a', b'), top and left with (a, b, a')(b, b', a').
            const bool firstWinding = (0 == edge || 3 == edge);
            for (int k = 0; k < LOD_QUADS; ++k)
            {
                const Ogre::uint16 a = static_cast<Ogre::uint16>(innerIndex(edge, k));
                const Ogre::uint16 b = static_cast<Ogre::uint16>(innerIndex(edge, k + 1));
                // No skirt in and around a cave entrance: it would hang into the shallow start of the tunnel
                if (false == holes.empty())
                {
                    const Ogre::Vector3& dirA = dirs[gi(static_cast<int>(a % LOD_VERTS), static_cast<int>(a / LOD_VERTS))];
                    const Ogre::Vector3& dirB = dirs[gi(static_cast<int>(b % LOD_VERTS), static_cast<int>(b / LOD_VERTS))];
                    if (true == this->lodPointInHoles(holes, (dirA + dirB).normalisedCopy(), -1.0f))
                    {
                        continue;
                    }
                }
                const Ogre::uint16 as = static_cast<Ogre::uint16>(innerCount + static_cast<size_t>(edge) * LOD_VERTS + static_cast<size_t>(k));
                const Ogre::uint16 bs = static_cast<Ogre::uint16>(innerCount + static_cast<size_t>(edge) * LOD_VERTS + static_cast<size_t>(k + 1));
                if (true == firstWinding)
                {
                    outIndices[w++] = a;
                    outIndices[w++] = as;
                    outIndices[w++] = b;
                    outIndices[w++] = b;
                    outIndices[w++] = as;
                    outIndices[w++] = bs;
                }
                else
                {
                    outIndices[w++] = a;
                    outIndices[w++] = b;
                    outIndices[w++] = as;
                    outIndices[w++] = b;
                    outIndices[w++] = bs;
                    outIndices[w++] = as;
                }
            }
        }

        // Quads left out for cave entrances: only the written indices are used
        outIndexCount = w;
        outAabb = Ogre::Aabb::newFromExtents(minPos, maxPos);
    }

    void PlanetTerraComponent::lodRequestBuild(uint64_t key)
    {
        float* vertices = nullptr;
        Ogre::uint16* indices = nullptr;
        size_t vertexCount = 0u;
        size_t indexCount = 0u;
        Ogre::Aabb aabb;
        this->lodBuildChunkData(key, vertices, vertexCount, indices, indexCount, aabb);

        LodChunkGpuPtr gpu = std::make_shared<LodChunkGpu>();
        LodChunk& chunk = this->lodChunks[key];
        chunk.pending = gpu;
        chunk.pendingVersion = this->lodHeightVersion;

        PlanetTerra* p = this->planet;
        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
        const Ogre::String meshName = this->gameObjectPtr->getName() + "_LodChunk_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_" + Ogre::StringConverter::toString(++this->lodMeshCounter);

        // enqueue (no wait): the logic thread never blocks on chunk creation
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, p, gpu, vertices, vertexCount, indices, indexCount, aabb, meshName, sceneManager]()
        {
            Ogre::VaoManager* vaoManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getVaoManager();

            Ogre::VertexElement2Vec elements;
            elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_POSITION));
            elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_NORMAL));
            elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT4, Ogre::VES_TANGENT));
            elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT2, Ogre::VES_TEXTURE_COORDINATES));
            elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT2, Ogre::VES_TEXTURE_COORDINATES));

            Ogre::VertexBufferPacked* vertexBuffer = nullptr;
            Ogre::IndexBufferPacked* indexBuffer = nullptr;
            try
            {
                vertexBuffer = vaoManager->createVertexBuffer(elements, vertexCount, Ogre::BT_IMMUTABLE, vertices, false);
                indexBuffer = vaoManager->createIndexBuffer(Ogre::IndexBufferPacked::IT_16BIT, indexCount, Ogre::BT_IMMUTABLE, indices, false);
            }
            catch (Ogre::Exception& e)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetTerraComponent] LOD chunk buffer creation failed: " + e.getDescription());
                if (nullptr != vertexBuffer)
                {
                    vaoManager->destroyVertexBuffer(vertexBuffer);
                }
                OGRE_FREE_SIMD(vertices, Ogre::MEMCATEGORY_GEOMETRY);
                OGRE_FREE_SIMD(indices, Ogre::MEMCATEGORY_GEOMETRY);
                gpu->ready.store(true, std::memory_order_release); // empty chunk, never attached
                return;
            }
            // keepAsShadow = false: the data was copied, free our copies
            OGRE_FREE_SIMD(vertices, Ogre::MEMCATEGORY_GEOMETRY);
            OGRE_FREE_SIMD(indices, Ogre::MEMCATEGORY_GEOMETRY);

            Ogre::VertexBufferPackedVec vertexBuffers;
            vertexBuffers.push_back(vertexBuffer);
            Ogre::VertexArrayObject* vao = vaoManager->createVertexArrayObject(vertexBuffers, indexBuffer, Ogre::OT_TRIANGLE_LIST);

            gpu->mesh = Ogre::MeshManager::getSingleton().createManual(meshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME, &lodChunkMeshLoader);
            Ogre::SubMesh* subMesh = gpu->mesh->createSubMesh();
            subMesh->mVao[Ogre::VpNormal].push_back(vao);
            subMesh->mVao[Ogre::VpShadow].push_back(vao);
            gpu->mesh->_setBounds(aabb, false);
            gpu->mesh->_setBoundingSphereRadius(aabb.getRadiusOrigin());

            gpu->item = sceneManager->createItem(gpu->mesh, Ogre::SCENE_DYNAMIC);
            gpu->item->setName(meshName);

            if (nullptr != p && nullptr != p->getItem())
            {
                Ogre::Item* coarseItem = p->getItem();
                // Same GameObject in the user any: editor picking / MathHelper raycasts land on PlanetTerraComponent::checkRayIntersect
                gpu->item->getUserObjectBindings().setUserAny(coarseItem->getUserObjectBindings().getUserAny());
                this->lodSyncItemPropertiesInternal(coarseItem, gpu->item);
            }

            this->lodRenderChunks.push_back(gpu);
            gpu->ready.store(true, std::memory_order_release);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "PlanetTerraComponent::lodBuildChunk");
    }

    void PlanetTerraComponent::lodSyncItemPropertiesInternal(Ogre::Item* sourceItem, Ogre::Item* chunkItem)
    {
        if (nullptr == sourceItem || nullptr == chunkItem)
        {
            return;
        }

        if (sourceItem->getNumSubItems() > 0 && chunkItem->getNumSubItems() > 0)
        {
            Ogre::HlmsDatablock* datablock = sourceItem->getSubItem(0)->getDatablock();
            if (nullptr != datablock && chunkItem->getSubItem(0)->getDatablock() != datablock)
            {
                chunkItem->getSubItem(0)->setDatablock(datablock);
            }
        }
        if (chunkItem->getCastShadows() != sourceItem->getCastShadows())
        {
            chunkItem->setCastShadows(sourceItem->getCastShadows());
        }
        if (chunkItem->getRenderQueueGroup() != sourceItem->getRenderQueueGroup())
        {
            chunkItem->setRenderQueueGroup(sourceItem->getRenderQueueGroup());
        }
        if (chunkItem->getVisibilityFlags() != sourceItem->getVisibilityFlags())
        {
            chunkItem->setVisibilityFlags(sourceItem->getVisibilityFlags());
        }
        if (chunkItem->getQueryFlags() != sourceItem->getQueryFlags())
        {
            chunkItem->setQueryFlags(sourceItem->getQueryFlags());
        }
    }

    // =========================================================================
    //  Blend weight atlas (6 cube faces) for the LOD chunks
    // =========================================================================

    namespace
    {
        // Atlas texel -> equirectangular sample position, shared by all planets with the same sizes (logic thread only)
        struct BlendAtlasLookup
        {
            int equirectSize = 0;
            int faceSize = 0;
            std::vector<float> coords; // x, y in equirect texels (texel centre = integer), per atlas texel
        };

        const BlendAtlasLookup& getBlendAtlasLookup(int equirectSize, int faceSize, int atlasWidth, int atlasHeight, Ogre::Vector3 (*faceToDirection)(int, Ogre::Real, Ogre::Real))
        {
            static BlendAtlasLookup lookup;
            if (lookup.equirectSize == equirectSize && lookup.faceSize == faceSize && false == lookup.coords.empty())
            {
                return lookup;
            }

            lookup.equirectSize = equirectSize;
            lookup.faceSize = faceSize;
            lookup.coords.assign(static_cast<size_t>(atlasWidth) * static_cast<size_t>(atlasHeight) * 2u, 0.0f);

            const int tile = faceSize + 2;
            const Ogre::Real size = static_cast<Ogre::Real>(equirectSize);
            for (int face = 0; face < 6; ++face)
            {
                const int tileX = face % 3;
                const int tileY = face / 3;
                for (int y = 0; y < tile; ++y)
                {
                    // Border texels (y = 0, y = tile - 1) lie just beyond the face, so bilinear filtering at the face edge is correct
                    const Ogre::Real t = (static_cast<Ogre::Real>(y - 1) + 0.5f) / static_cast<Ogre::Real>(faceSize) * 2.0f - 1.0f;
                    for (int x = 0; x < tile; ++x)
                    {
                        const Ogre::Real s = (static_cast<Ogre::Real>(x - 1) + 0.5f) / static_cast<Ogre::Real>(faceSize) * 2.0f - 1.0f;
                        const Ogre::Vector3 dir = faceToDirection(face, s, t);

                        // Same mapping as PlanetTerra (paint brush, UV0 of the 64x64 mesh): u = theta / 2pi, v = phi / pi
                        Ogre::Real u = std::atan2(dir.z, dir.x) / Ogre::Math::TWO_PI;
                        if (u < 0.0f)
                        {
                            u += 1.0f;
                        }
                        const Ogre::Real v = std::acos(Ogre::Math::Clamp(dir.y, -1.0f, 1.0f)) / Ogre::Math::PI;

                        const size_t index = (static_cast<size_t>(tileY * tile + y) * static_cast<size_t>(atlasWidth) + static_cast<size_t>(tileX * tile + x)) * 2u;
                        lookup.coords[index] = u * size - 0.5f;
                        lookup.coords[index + 1u] = v * size - 0.5f;
                    }
                }
            }
            return lookup;
        }
    }

    bool PlanetTerraComponent::lodBuildBlendAtlas(void)
    {
        this->lodAtlasFaceSize = 0;
        this->lodAtlasWidth = 0;
        this->lodAtlasHeight = 0;
        this->lodAtlasData.clear();

        if (nullptr == this->planet || nullptr == this->planet->getBlendTex() || 0u == this->blendTexSize->getUInt())
        {
            return false;
        }

        const int size = this->planet->getBlendTexSize();
        const std::vector<uint8_t> blend = this->planet->getBlendDataCopy();
        if (size < 8 || blend.size() < static_cast<size_t>(size) * static_cast<size_t>(size) * 4u)
        {
            return false;
        }

        // A face covers 90 degrees: size / 4 texels keep the equator resolution of the equirectangular map
        int faceSize = std::max(16, size / 4);
        bool canyonResolution = false;
        if (true == this->canyonActive && this->canyonDepthValue > 0.0f)
        {
            // Canyon walls need finer weights than the blend map: about 12 texels across a main canyon, at most 1024 per face
            const Ogre::Real faceMetres = this->lodRadius * Ogre::Math::HALF_PI;
            const Ogre::Real texelMetres = std::max(1.0f, this->canyonWidth->getReal() / 12.0f);
            const int wanted = std::min(1024, static_cast<int>(std::ceil(faceMetres / texelMetres)));
            if (wanted > faceSize)
            {
                faceSize = wanted;
                canyonResolution = true;
            }
        }
        const int tile = faceSize + 2;
        const int width = tile * 3;
        const int height = tile * 2;

        // The shared lookup only for the blend map resolution (a canyon resolution lookup would hold up to 50 MB for the whole run)
        const BlendAtlasLookup* lookup = false == canyonResolution ? &getBlendAtlasLookup(size, faceSize, width, height, &PlanetTerraComponent::lodFaceToDirection) : nullptr;

        this->lodAtlasData.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);
        const size_t texelCount = static_cast<size_t>(width) * static_cast<size_t>(height);
        for (size_t i = 0u; i < texelCount; ++i)
        {
            float fx = 0.0f;
            float fy = 0.0f;
            if (nullptr != lookup)
            {
                fx = lookup->coords[i * 2u];
                fy = lookup->coords[i * 2u + 1u];
            }
            else
            {
                // Same mapping as getBlendAtlasLookup, computed per texel
                const int atlasX = static_cast<int>(i % static_cast<size_t>(width));
                const int atlasY = static_cast<int>(i / static_cast<size_t>(width));
                const int face = (atlasY / tile) * 3 + atlasX / tile;
                const Ogre::Real s = (static_cast<Ogre::Real>(atlasX % tile - 1) + 0.5f) / static_cast<Ogre::Real>(faceSize) * 2.0f - 1.0f;
                const Ogre::Real t = (static_cast<Ogre::Real>(atlasY % tile - 1) + 0.5f) / static_cast<Ogre::Real>(faceSize) * 2.0f - 1.0f;
                const Ogre::Vector3 dir = lodFaceToDirection(face, s, t);
                Ogre::Real u = std::atan2(dir.z, dir.x) / Ogre::Math::TWO_PI;
                if (u < 0.0f)
                {
                    u += 1.0f;
                }
                const Ogre::Real v = std::acos(Ogre::Math::Clamp(dir.y, -1.0f, 1.0f)) / Ogre::Math::PI;
                fx = u * static_cast<Ogre::Real>(size) - 0.5f;
                fy = v * static_cast<Ogre::Real>(size) - 0.5f;
            }
            fy = Ogre::Math::Clamp(fy, 0.0f, static_cast<float>(size - 1));
            const int x0 = static_cast<int>(std::floor(fx));
            const int y0 = static_cast<int>(std::floor(fy));
            const float tx = fx - static_cast<float>(x0);
            const float ty = fy - static_cast<float>(y0);
            // u wraps around (theta), v is clamped at the poles
            const int xa = ((x0 % size) + size) % size;
            const int xb = (xa + 1) % size;
            const int ya = std::min(y0, size - 1);
            const int yb = std::min(y0 + 1, size - 1);

            const uint8_t* p00 = &blend[(static_cast<size_t>(ya) * static_cast<size_t>(size) + static_cast<size_t>(xa)) * 4u];
            const uint8_t* p10 = &blend[(static_cast<size_t>(ya) * static_cast<size_t>(size) + static_cast<size_t>(xb)) * 4u];
            const uint8_t* p01 = &blend[(static_cast<size_t>(yb) * static_cast<size_t>(size) + static_cast<size_t>(xa)) * 4u];
            const uint8_t* p11 = &blend[(static_cast<size_t>(yb) * static_cast<size_t>(size) + static_cast<size_t>(xb)) * 4u];
            uint8_t* out = &this->lodAtlasData[i * 4u];
            for (int channel = 0; channel < 4; ++channel)
            {
                const float top = static_cast<float>(p00[channel]) + (static_cast<float>(p10[channel]) - static_cast<float>(p00[channel])) * tx;
                const float bottom = static_cast<float>(p01[channel]) + (static_cast<float>(p11[channel]) - static_cast<float>(p01[channel])) * tx;
                out[channel] = static_cast<uint8_t>(Ogre::Math::Clamp(top + (bottom - top) * ty + 0.5f, 0.0f, 255.0f));
            }
        }

        // Canyon walls: rock on the risers, layers on the benches, sand on the floor (same canyon field as the height)
        this->lodCanyonPaintAtlas(faceSize, width);

        this->lodAtlasFaceSize = faceSize;
        this->lodAtlasWidth = width;
        this->lodAtlasHeight = height;
        return true;
    }

    Ogre::Vector2 PlanetTerraComponent::lodAtlasUv(int face, Ogre::Real s, Ogre::Real t) const
    {
        // Texel k of a face has its centre at s = (k + 0.5) / faceSize * 2 - 1, behind a 1 texel border
        const Ogre::Real faceSize = static_cast<Ogre::Real>(this->lodAtlasFaceSize);
        const Ogre::Real tile = faceSize + 2.0f;
        const Ogre::Real px = static_cast<Ogre::Real>(face % 3) * tile + 1.0f + (s + 1.0f) * 0.5f * faceSize;
        const Ogre::Real py = static_cast<Ogre::Real>(face / 3) * tile + 1.0f + (t + 1.0f) * 0.5f * faceSize;
        return Ogre::Vector2(px / static_cast<Ogre::Real>(this->lodAtlasWidth), py / static_cast<Ogre::Real>(this->lodAtlasHeight));
    }

    void PlanetTerraComponent::lodCreateAtlasTextureInternal(void)
    {
        // Render thread (lodStart)
        this->lodDestroyAtlasTextureInternal();
        if (this->lodAtlasFaceSize <= 0 || true == this->lodAtlasData.empty())
        {
            return;
        }

        Ogre::TextureGpuManager* textureManager = this->gameObjectPtr->getSceneManager()->getDestinationRenderSystem()->getTextureGpuManager();
        const Ogre::uint32 width = static_cast<Ogre::uint32>(this->lodAtlasWidth);
        const Ogre::uint32 height = static_cast<Ogre::uint32>(this->lodAtlasHeight);

        // Same setup as PlanetTerra::createBlendWeightTexture (format, flags, immediate residency)
        this->lodAtlasTex = textureManager->createTexture(this->gameObjectPtr->getName() + "_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_blendAtlas", Ogre::GpuPageOutStrategy::SaveToSystemRam,
            Ogre::TextureFlags::RenderToTexture, Ogre::TextureTypes::Type2D);
        this->lodAtlasTex->setResolution(width, height);
        this->lodAtlasTex->setPixelFormat(Ogre::PFG_RGBA8_UNORM_SRGB);
        this->lodAtlasTex->_transitionTo(Ogre::GpuResidency::Resident, reinterpret_cast<Ogre::uint8*>(0));
        this->lodAtlasTex->_setNextResidencyStatus(Ogre::GpuResidency::Resident);

        Ogre::StagingTexture* staging = textureManager->getStagingTexture(width, height, 1u, 1u, Ogre::PFG_RGBA8_UNORM_SRGB);
        staging->startMapRegion();
        Ogre::TextureBox box = staging->mapRegion(width, height, 1u, 1u, Ogre::PFG_RGBA8_UNORM_SRGB);
        const size_t rowBytes = static_cast<size_t>(width) * 4u;
        for (Ogre::uint32 y = 0u; y < height; ++y)
        {
            memcpy(box.at(0u, y, 0u), &this->lodAtlasData[static_cast<size_t>(y) * rowBytes], rowBytes);
        }
        staging->stopMapRegion();
        staging->upload(box, this->lodAtlasTex, 0u);
        textureManager->removeStagingTexture(staging);
    }

    void PlanetTerraComponent::lodDestroyAtlasTextureInternal(void)
    {
        // Render thread
        if (nullptr == this->lodAtlasTex)
        {
            return;
        }
        if (true == this->lodAtlasBound)
        {
            this->lodBindBlendTextureInternal(false);
        }
        Ogre::TextureGpuManager* textureManager = this->gameObjectPtr->getSceneManager()->getDestinationRenderSystem()->getTextureGpuManager();
        textureManager->destroyTexture(this->lodAtlasTex);
        this->lodAtlasTex = nullptr;
        this->lodAtlasBound = false;
    }

    void PlanetTerraComponent::lodBindBlendTextureInternal(bool useAtlas)
    {
        // Render thread: detail weight map of the shared (cloned) datablock of the 64x64 item and the chunks
        this->lodAtlasBound = true == useAtlas && nullptr != this->lodAtlasTex;
        if (nullptr == this->planet || nullptr == this->planet->getItem() || nullptr == this->planet->getBlendTex() || 0u == this->blendTexSize->getUInt())
        {
            return;
        }
        Ogre::HlmsPbsDatablock* pbsDb = dynamic_cast<Ogre::HlmsPbsDatablock*>(this->planet->getItem()->getSubItem(0)->getDatablock());
        if (nullptr == pbsDb)
        {
            return;
        }
        // Never touch the shared template (see wireBlendTextureToPbsDatablockInternal)
        const Ogre::String* dbName = pbsDb->getNameStr();
        if (nullptr == dbName || dbName->find("__") == Ogre::String::npos)
        {
            return;
        }
        pbsDb->setTexture(Ogre::PBSM_DETAIL_WEIGHT, true == this->lodAtlasBound ? this->lodAtlasTex : this->planet->getBlendTex());
    }

    void PlanetTerraComponent::lodApplyTextureSetupInternal(Ogre::HlmsPbsDatablock* pbsDb)
    {
        if (nullptr == pbsDb)
        {
            return;
        }

        // Never touch the shared template (see wireBlendTextureToPbsDatablockInternal)
        const Ogre::String* dbName = pbsDb->getNameStr();
        if (nullptr == dbName || dbName->find("__") == Ogre::String::npos)
        {
            return;
        }

        // LOD chunks: UV1 is in tiles of 'LOD Texture Tile Size' (metres on the cube face), so base and
        // detail maps use UV1 with scale 1. Without LOD the detail maps use UV0 * 'Detail UV Scale' as before.
        // The detail weight (blend) map always stays on UV0 (equirectangular, same as the paint brush).
        const Ogre::uint8 detailUvSet = true == this->lodTextureMode ? 1u : 0u;
        const Ogre::Real detailScale = true == this->lodTextureMode ? 1.0f : std::max(1.0f, this->detailUVScale->getReal());

        const Ogre::PbsTextureTypes detailTypes[8] = {Ogre::PBSM_DETAIL0, Ogre::PBSM_DETAIL1, Ogre::PBSM_DETAIL2, Ogre::PBSM_DETAIL3, Ogre::PBSM_DETAIL0_NM, Ogre::PBSM_DETAIL1_NM, Ogre::PBSM_DETAIL2_NM, Ogre::PBSM_DETAIL3_NM};
        for (int i = 0; i < 8; ++i)
        {
            if (pbsDb->getTextureUvSource(detailTypes[i]) != detailUvSet)
            {
                pbsDb->setTextureUvSource(detailTypes[i], detailUvSet);
            }
        }
        for (Ogre::uint8 layer = 0u; layer < 4u; ++layer)
        {
            pbsDb->setDetailMapOffsetScale(layer, Ogre::Vector4(0.0f, 0.0f, detailScale, detailScale));
        }
    }

    void PlanetTerraComponent::lodDestroyAllInternal(void)
    {
        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
        for (LodChunkGpuPtr& gpu : this->lodRenderChunks)
        {
            if (nullptr != gpu->item)
            {
                if (true == gpu->item->isAttached())
                {
                    gpu->item->detachFromParent();
                }
                gpu->attached = false;
                sceneManager->destroyItem(gpu->item);
                gpu->item = nullptr;
            }
            if (false == gpu->mesh.isNull())
            {
                Ogre::MeshManager::getSingleton().remove(gpu->mesh->getHandle());
                gpu->mesh.reset();
            }
        }
        this->lodRenderChunks.clear();
    }

    void PlanetTerraComponent::lodUpdate(Ogre::Real dt)
    {
        if (false == this->lodRunning || nullptr == this->planet || true == this->lodCoarseHeights.empty())
        {
            return;
        }

        // City flatten areas changed: every chunk is rebuilt in place (old meshes stay until the new ones are ready), collision tiles follow
        if (true == this->cityFlattenChanged.exchange(false))
        {
            this->lodInvalidateAll();
        }

        Ogre::Camera* camera = nullptr;
        if (nullptr != AppStateManager::getSingletonPtr()->getCameraManager())
        {
            camera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
        }
        if (nullptr == camera)
        {
            return;
        }

        // Camera in planet-local coordinates (chunks hang at the planet node)
        Ogre::Vector3 cameraLocal = this->gameObjectPtr->getOrientation().Inverse() * (camera->getDerivedPosition() - this->gameObjectPtr->getPosition());
        cameraLocal /= this->gameObjectPtr->getScale();

        const std::chrono::steady_clock::time_point frameStart = std::chrono::steady_clock::now();

        // Collision matching the visible surface (only while the planet stands still)
        this->lodUpdateCollision(cameraLocal);

        LodRenderBatch& batch = this->lodBatch;

        // 1) Promote finished builds. A rebuilt chunk replaces its old mesh in one render command (no gap).
        for (auto& entry : this->lodChunks)
        {
            LodChunk& chunk = entry.second;
            if (nullptr != chunk.pending && true == chunk.pending->ready.load(std::memory_order_acquire))
            {
                LodChunkGpuPtr old = chunk.current;
                chunk.current = chunk.pending;
                chunk.pending.reset();
                chunk.builtVersion = chunk.pendingVersion;
                if (nullptr != old)
                {
                    if (true == chunk.rendered)
                    {
                        batch.swaps.emplace_back(old, chunk.current);
                    }
                    else
                    {
                        batch.destroy.push_back(old);
                    }
                }
                this->lodRenderDirty = true;
            }
        }

        // 2) Quadtree selection, only when the camera moved noticeably
        const Ogre::Real finestEdge = this->lodRadius * Ogre::Math::HALF_PI / static_cast<Ogre::Real>(1 << this->lodMaxDepth);
        if (true == this->lodSelectionRequested || cameraLocal.distance(this->lodLastCameraLocal) > std::max(0.5f, finestEdge * 0.125f))
        {
            this->lodSelectionRequested = false;
            this->lodLastCameraLocal = cameraLocal;

            std::vector<std::pair<Ogre::Real, uint64_t>> leaves;
            std::unordered_set<uint64_t> split;
            leaves.reserve(this->lodDesiredLeaves.size() + 16u);
            for (int face = 0; face < 6; ++face)
            {
                this->lodSelectNode(face, 0, 0, 0, cameraLocal, leaves, split);
            }
            std::sort(leaves.begin(), leaves.end(),
                [](const std::pair<Ogre::Real, uint64_t>& a, const std::pair<Ogre::Real, uint64_t>& b)
                {
                    return a.first < b.first;
                });

            this->lodSplitNodes.swap(split);
            this->lodDesiredLeaves.swap(leaves);
            this->lodDesiredSet.clear();
            for (const auto& leaf : this->lodDesiredLeaves)
            {
                this->lodDesiredSet.insert(leaf.second);
            }
            this->lodRenderDirty = true;
        }

        // 3) Builds within the per-frame budget: the 6 face roots first (they are the fallback that
        //    covers everything and are never destroyed), then missing leaves by distance, then stale ones.
        //    Besides 'Chunks Per Frame' a time budget: as soon as this frame's LOD work (incl. a collision tile)
        //    took LOD_FRAME_BUDGET_MS, the rest waits for the next frame (at least one build per frame).
        const unsigned int maxBuilds = std::max(1u, this->lodChunksPerFrame->getUInt());
        unsigned int budget = maxBuilds;
        unsigned int built = 0u;
        auto checkTimeBudget = [&built, &budget, &frameStart]()
        {
            if (built >= 1u && lodElapsedMs(frameStart) >= LOD_FRAME_BUDGET_MS)
            {
                budget = built;
            }
        };
        auto needsBuild = [this](uint64_t key, bool allowStale) -> bool
        {
            const auto it = this->lodChunks.find(key);
            if (it == this->lodChunks.end())
            {
                return true;
            }
            const LodChunk& chunk = it->second;
            if (nullptr != chunk.pending)
            {
                return false;
            }
            if (nullptr == chunk.current)
            {
                return true;
            }
            return true == allowStale && chunk.builtVersion != this->lodHeightVersion;
        };
        for (int face = 0; face < 6 && built < budget; ++face)
        {
            const uint64_t rootKey = lodMakeKey(face, 0, 0, 0);
            if (true == needsBuild(rootKey, true))
            {
                this->lodRequestBuild(rootKey);
                ++built;
                checkTimeBudget();
            }
        }
        for (size_t i = 0u; i < this->lodDesiredLeaves.size() && built < budget; ++i)
        {
            const uint64_t key = this->lodDesiredLeaves[i].second;
            if (true == needsBuild(key, false))
            {
                this->lodRequestBuild(key);
                ++built;
                checkTimeBudget();
            }
        }
        for (size_t i = 0u; i < this->lodDesiredLeaves.size() && built < budget; ++i)
        {
            const uint64_t key = this->lodDesiredLeaves[i].second;
            if (true == needsBuild(key, true))
            {
                this->lodRequestBuild(key);
                ++built;
                checkTimeBudget();
            }
        }

        // 4) Which ready chunks are shown
        if (true == this->lodRenderDirty)
        {
            this->lodRenderDirty = false;

            std::vector<uint64_t> renderKeys;
            renderKeys.reserve(this->lodDesiredLeaves.size() + 16u);
            bool covered = true;
            for (int face = 0; face < 6; ++face)
            {
                covered = this->lodCover(lodMakeKey(face, 0, 0, 0), renderKeys) && covered;
            }
            if (false == covered)
            {
                // Until the 6 roots exist: the classic 64x64 mesh, no chunk (no z-fighting)
                renderKeys.clear();
            }

            std::unordered_set<uint64_t> newRendered(renderKeys.begin(), renderKeys.end());
            for (const uint64_t key : this->lodRenderedKeys)
            {
                if (newRendered.find(key) == newRendered.end())
                {
                    auto it = this->lodChunks.find(key);
                    if (it != this->lodChunks.end() && true == it->second.rendered)
                    {
                        it->second.rendered = false;
                        if (nullptr != it->second.current)
                        {
                            batch.detach.push_back(it->second.current);
                        }
                    }
                }
            }
            for (const uint64_t key : renderKeys)
            {
                auto it = this->lodChunks.find(key);
                if (it != this->lodChunks.end() && false == it->second.rendered)
                {
                    it->second.rendered = true;
                    batch.attach.push_back(it->second.current);
                }
            }
            this->lodRenderedKeys.swap(newRendered);

            const bool wantCoarseVisible = false == covered;
            if (wantCoarseVisible != this->lodCoarseVisible)
            {
                this->lodCoarseVisible = wantCoarseVisible;
                batch.coarseVisible = true == wantCoarseVisible ? 1 : 0;
            }

            // 5) Destroy chunks nobody needs any more (not desired, not shown, no build in flight; roots stay)
            for (auto it = this->lodChunks.begin(); it != this->lodChunks.end();)
            {
                int face, level, x, y;
                lodSplitKey(it->first, face, level, x, y);
                LodChunk& chunk = it->second;
                const bool keep = 0 == level || true == chunk.rendered || nullptr != chunk.pending || this->lodDesiredSet.find(it->first) != this->lodDesiredSet.end();
                if (true == keep)
                {
                    ++it;
                    continue;
                }
                if (nullptr != chunk.current)
                {
                    batch.destroy.push_back(chunk.current);
                }
                it = this->lodChunks.erase(it);
            }
        }

        // Shore map for the planet ocean (own time budget)
        this->shoreUpdate(cameraLocal, dt);

        // 6) Periodic property sync (datablock, shadows, render queue, flags) and re-hiding of the
        //    64x64 item (GameObject::setVisible shows every object attached to the node again)
        this->lodSyncTimer += dt;
        if (this->lodSyncTimer >= 0.5f)
        {
            this->lodSyncTimer = 0.0f;
            batch.syncProperties = true;
        }

        if (true == batch.isEmpty())
        {
            return;
        }

        // 7) One render command for everything collected this frame
        PlanetTerra* p = this->planet;
        Ogre::SceneNode* node = this->gameObjectPtr->getSceneNode();
        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
        const bool goVisible = this->gameObjectPtr->isVisible();
        const bool coarseShouldBeVisible = this->lodCoarseVisible;
        LodRenderBatch work = std::move(batch);
        this->lodBatch = LodRenderBatch();

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, p, node, sceneManager, goVisible, coarseShouldBeVisible, work = std::move(work)]()
        {
            if (nullptr == node)
            {
                return;
            }
            Ogre::Item* coarseItem = nullptr != p ? p->getItem() : nullptr;

            auto attachGpu = [&](const LodChunkGpuPtr& gpu)
            {
                if (nullptr == gpu || nullptr == gpu->item || true == gpu->attached)
                {
                    return;
                }
                if (gpu->item->isStatic() != node->isStatic())
                {
                    gpu->item->setStatic(node->isStatic());
                }
                if (nullptr != coarseItem)
                {
                    this->lodSyncItemPropertiesInternal(coarseItem, gpu->item);
                }
                node->attachObject(gpu->item);
                gpu->item->setVisible(goVisible);
                gpu->attached = true;
                if (true == node->isStatic())
                {
                    sceneManager->notifyStaticDirty(node);
                }
            };
            auto detachGpu = [&](const LodChunkGpuPtr& gpu)
            {
                if (nullptr == gpu || nullptr == gpu->item || false == gpu->attached)
                {
                    return;
                }
                node->detachObject(gpu->item);
                gpu->attached = false;
                if (true == node->isStatic())
                {
                    sceneManager->notifyStaticDirty(node);
                }
            };
            auto destroyGpu = [&](const LodChunkGpuPtr& gpu)
            {
                if (nullptr == gpu)
                {
                    return;
                }
                detachGpu(gpu);
                if (nullptr != gpu->item)
                {
                    sceneManager->destroyItem(gpu->item);
                    gpu->item = nullptr;
                }
                if (false == gpu->mesh.isNull())
                {
                    Ogre::MeshManager::getSingleton().remove(gpu->mesh->getHandle());
                    gpu->mesh.reset();
                }
                auto found = std::find(this->lodRenderChunks.begin(), this->lodRenderChunks.end(), gpu);
                if (found != this->lodRenderChunks.end())
                {
                    *found = this->lodRenderChunks.back();
                    this->lodRenderChunks.pop_back();
                }
            };

            for (const auto& swap : work.swaps)
            {
                if (nullptr != swap.first && true == swap.first->attached)
                {
                    detachGpu(swap.first);
                    attachGpu(swap.second);
                }
                destroyGpu(swap.first);
            }
            for (const LodChunkGpuPtr& gpu : work.detach)
            {
                detachGpu(gpu);
            }
            for (const LodChunkGpuPtr& gpu : work.attach)
            {
                attachGpu(gpu);
            }
            for (const LodChunkGpuPtr& gpu : work.destroy)
            {
                destroyGpu(gpu);
            }

            if (nullptr != coarseItem)
            {
                const bool coarseVisible = true == coarseShouldBeVisible && true == goVisible;
                if (coarseItem->getVisible() != coarseVisible)
                {
                    coarseItem->setVisible(coarseVisible);
                }

                // Chunks shown (coarse mesh covered) -> cube face atlas, else the equirectangular map of the 64x64 mesh
                const bool useAtlas = false == coarseShouldBeVisible && nullptr != this->lodAtlasTex;
                if (useAtlas != this->lodAtlasBound)
                {
                    this->lodBindBlendTextureInternal(useAtlas);
                }

                if (true == work.syncProperties)
                {
                    for (const LodChunkGpuPtr& gpu : this->lodRenderChunks)
                    {
                        this->lodSyncItemPropertiesInternal(coarseItem, gpu->item);
                    }
                }
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "PlanetTerraComponent::lodUpdate");
    }

    // ── LOD attribute setters / getters ─────────────────────────────────────

    void PlanetTerraComponent::setLodEnabled(bool lodEnabled)
    {
        this->lodEnabled->setValue(lodEnabled);
        if (true == lodEnabled && true == this->bConnected)
        {
            this->lodStart();
        }
        else if (false == lodEnabled)
        {
            this->lodStop();
        }
    }

    bool PlanetTerraComponent::getLodEnabled(void) const
    {
        return this->lodEnabled->getBool();
    }

    void PlanetTerraComponent::setLodTargetQuadSize(Ogre::Real quadSize)
    {
        this->lodTargetQuadSize->setValue(Ogre::Math::Clamp(quadSize, 0.25f, 100.0f));
        if (true == this->lodRunning)
        {
            this->lodStop();
            this->lodStart();
        }
    }

    Ogre::Real PlanetTerraComponent::getLodTargetQuadSize(void) const
    {
        return this->lodTargetQuadSize->getReal();
    }

    void PlanetTerraComponent::setLodSplitFactor(Ogre::Real splitFactor)
    {
        this->lodSplitFactor->setValue(Ogre::Math::Clamp(splitFactor, 1.0f, 8.0f));
        this->lodSelectionRequested = true;
    }

    Ogre::Real PlanetTerraComponent::getLodSplitFactor(void) const
    {
        return this->lodSplitFactor->getReal();
    }

    void PlanetTerraComponent::setLodDetailAmplitude(Ogre::Real amplitude)
    {
        this->lodDetailAmplitude->setValue(Ogre::Math::Clamp(amplitude, 0.0f, 50.0f));
        if (true == this->lodRunning)
        {
            this->lodInvalidateAll();
        }
    }

    Ogre::Real PlanetTerraComponent::getLodDetailAmplitude(void) const
    {
        return this->lodDetailAmplitude->getReal();
    }

    void PlanetTerraComponent::setLodDetailWavelength(Ogre::Real wavelength)
    {
        this->lodDetailWavelength->setValue(Ogre::Math::Clamp(wavelength, 1.0f, 1000.0f));
        if (true == this->lodRunning)
        {
            this->lodInvalidateAll();
        }
    }

    Ogre::Real PlanetTerraComponent::getLodDetailWavelength(void) const
    {
        return this->lodDetailWavelength->getReal();
    }

    void PlanetTerraComponent::setCraterDensity(Ogre::Real density)
    {
        this->craterDensity->setValue(Ogre::Math::Clamp(density, 0.0f, 1.0f));
        if (true == this->lodRunning)
        {
            this->lodInvalidateAll();
        }
    }

    Ogre::Real PlanetTerraComponent::getCraterDensity(void) const
    {
        return this->craterDensity->getReal();
    }

    void PlanetTerraComponent::setCraterMaxRadius(Ogre::Real maxRadius)
    {
        this->craterMaxRadius->setValue(Ogre::Math::Clamp(maxRadius, 2.0f, 5000.0f));
        if (true == this->lodRunning)
        {
            this->lodInvalidateAll();
        }
    }

    Ogre::Real PlanetTerraComponent::getCraterMaxRadius(void) const
    {
        return this->craterMaxRadius->getReal();
    }

    void PlanetTerraComponent::setCraterMinRadius(Ogre::Real minRadius)
    {
        this->craterMinRadius->setValue(Ogre::Math::Clamp(minRadius, 0.5f, 1000.0f));
        if (true == this->lodRunning)
        {
            this->lodInvalidateAll();
        }
    }

    Ogre::Real PlanetTerraComponent::getCraterMinRadius(void) const
    {
        return this->craterMinRadius->getReal();
    }

    void PlanetTerraComponent::setCraterDepth(Ogre::Real depth)
    {
        this->craterDepth->setValue(Ogre::Math::Clamp(depth, 0.05f, 1.0f));
        if (true == this->lodRunning)
        {
            this->lodInvalidateAll();
        }
    }

    Ogre::Real PlanetTerraComponent::getCraterDepth(void) const
    {
        return this->craterDepth->getReal();
    }

    void PlanetTerraComponent::setCraterSeed(unsigned int seed)
    {
        this->craterSeed->setValue(seed);
        if (true == this->lodRunning)
        {
            this->lodInvalidateAll();
        }
    }

    unsigned int PlanetTerraComponent::getCraterSeed(void) const
    {
        return this->craterSeed->getUInt();
    }

    void PlanetTerraComponent::setCanyonCoverage(Ogre::Real coverage)
    {
        this->canyonCoverage->setValue(Ogre::Math::Clamp(coverage, 0.0f, 1.0f));
        if (true == this->lodRunning)
        {
            this->lodInvalidateAll();
        }
    }

    Ogre::Real PlanetTerraComponent::getCanyonCoverage(void) const
    {
        return this->canyonCoverage->getReal();
    }

    void PlanetTerraComponent::setCanyonScale(Ogre::Real scale)
    {
        this->canyonScale->setValue(Ogre::Math::Clamp(scale, 20.0f, 20000.0f));
        if (true == this->lodRunning)
        {
            this->lodInvalidateAll();
        }
    }

    Ogre::Real PlanetTerraComponent::getCanyonScale(void) const
    {
        return this->canyonScale->getReal();
    }

    void PlanetTerraComponent::setCanyonWidth(Ogre::Real width)
    {
        this->canyonWidth->setValue(Ogre::Math::Clamp(width, 2.0f, 5000.0f));
        if (true == this->lodRunning)
        {
            this->lodInvalidateAll();
        }
    }

    Ogre::Real PlanetTerraComponent::getCanyonWidth(void) const
    {
        return this->canyonWidth->getReal();
    }

    void PlanetTerraComponent::setCanyonDepth(Ogre::Real depth)
    {
        this->canyonDepth->setValue(Ogre::Math::Clamp(depth, 0.0f, 2000.0f));
        if (true == this->lodRunning)
        {
            this->lodInvalidateAll();
        }
    }

    Ogre::Real PlanetTerraComponent::getCanyonDepth(void) const
    {
        return this->canyonDepth->getReal();
    }

    void PlanetTerraComponent::setCanyonTerraceSteps(unsigned int steps)
    {
        this->canyonTerraceSteps->setValue(std::min(steps, 16u));
        if (true == this->lodRunning)
        {
            this->lodInvalidateAll();
        }
    }

    unsigned int PlanetTerraComponent::getCanyonTerraceSteps(void) const
    {
        return this->canyonTerraceSteps->getUInt();
    }

    void PlanetTerraComponent::setCanyonTerraceSharpness(Ogre::Real sharpness)
    {
        this->canyonTerraceSharpness->setValue(Ogre::Math::Clamp(sharpness, 0.0f, 0.95f));
        if (true == this->lodRunning)
        {
            this->lodInvalidateAll();
        }
    }

    Ogre::Real PlanetTerraComponent::getCanyonTerraceSharpness(void) const
    {
        return this->canyonTerraceSharpness->getReal();
    }

    void PlanetTerraComponent::setMesaStepHeight(Ogre::Real stepHeight)
    {
        this->mesaStepHeight->setValue(Ogre::Math::Clamp(stepHeight, 0.0f, 1000.0f));
        if (true == this->lodRunning)
        {
            this->lodInvalidateAll();
        }
    }

    Ogre::Real PlanetTerraComponent::getMesaStepHeight(void) const
    {
        return this->mesaStepHeight->getReal();
    }

    void PlanetTerraComponent::setCanyonSeed(unsigned int seed)
    {
        this->canyonSeed->setValue(seed);
        if (true == this->lodRunning)
        {
            this->lodInvalidateAll();
        }
    }

    unsigned int PlanetTerraComponent::getCanyonSeed(void) const
    {
        return this->canyonSeed->getUInt();
    }

    void PlanetTerraComponent::setLodTextureTileSize(Ogre::Real tileSize)
    {
        this->lodTextureTileSize->setValue(Ogre::Math::Clamp(tileSize, 0.25f, 1000.0f));
        if (true == this->lodRunning)
        {
            this->lodInvalidateAll();
        }
    }

    Ogre::Real PlanetTerraComponent::getLodTextureTileSize(void) const
    {
        return this->lodTextureTileSize->getReal();
    }

    void PlanetTerraComponent::setLodChunksPerFrame(unsigned int chunksPerFrame)
    {
        this->lodChunksPerFrame->setValue(std::max(1u, std::min(chunksPerFrame, 64u)));
    }

    unsigned int PlanetTerraComponent::getLodChunksPerFrame(void) const
    {
        return this->lodChunksPerFrame->getUInt();
    }

    // ── LOD collision ───────────────────────────────────────────────────────
    //
    // While the LOD runs, the visible surface (smooth + detail) differs from the 64x64 PhysicsArtifact hull by
    // up to several metres. Raycasts (player ground rays) ignore Newton's collision mode, so a disabled hull
    // would still be hit. Therefore, while the planet stands still (landed, orbit paused):
    //   1. a base hull (64x64 grid, each vertex at the lowest LOD height around it, minus a margin) replaces
    //      the PhysicsArtifact body (that one is removed from the world via setActivated(false)), so far away
    //      objects still have ground, always a bit below the visible surface;
    //   2. exact tiles (finest LOD level, same vertices as the visible chunks) around the camera.
    // As soon as the planet moves, everything is destroyed and the PhysicsArtifact body is active again
    // (bodies are static, never moved per frame). All bodies carry the PhysicsArtifactComponent as user data,
    // so contacts, gravity category and landing logic see "the planet" like before.

    uint64_t PlanetTerraComponent::lodDirectionToKey(const Ogre::Vector3& dir, int level)
    {
        const Ogre::Real ax = std::fabs(dir.x);
        const Ogre::Real ay = std::fabs(dir.y);
        const Ogre::Real az = std::fabs(dir.z);
        int face;
        if (ax >= ay && ax >= az)
        {
            face = dir.x >= 0.0f ? 0 : 1;
        }
        else if (ay >= az)
        {
            face = dir.y >= 0.0f ? 2 : 3;
        }
        else
        {
            face = dir.z >= 0.0f ? 4 : 5;
        }

        // Inverse of lodFaceToDirection: dir ~ axis + U * tan(s * pi/4) + V * tan(t * pi/4)
        const Ogre::Real major = std::max(1e-6f, dir.dotProduct(LOD_FACE_AXIS[face]));
        const Ogre::Real s = std::atan(dir.dotProduct(LOD_FACE_U[face]) / major) * 4.0f / Ogre::Math::PI;
        const Ogre::Real t = std::atan(dir.dotProduct(LOD_FACE_V[face]) / major) * 4.0f / Ogre::Math::PI;

        const int n = 1 << level;
        const int x = std::max(0, std::min(static_cast<int>(std::floor((s + 1.0f) * 0.5f * static_cast<Ogre::Real>(n))), n - 1));
        const int y = std::max(0, std::min(static_cast<int>(std::floor((t + 1.0f) * 0.5f * static_cast<Ogre::Real>(n))), n - 1));
        return lodMakeKey(face, level, x, y);
    }

    OgreNewt::Body* PlanetTerraComponent::lodCreateStaticBody(const std::vector<float>& vertices, const std::vector<int>& indices, bool optimize)
    {
        OgreNewt::World* world = nullptr != AppStateManager::getSingletonPtr()->getOgreNewtModule() ? AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt() : nullptr;
        if (nullptr == world || true == vertices.empty() || true == indices.empty())
        {
            return nullptr;
        }

        // The hull is in planet-local metres; the planet node scale is baked into the vertices (TreeCollision is mesh-local)
        const Ogre::Vector3 scale = this->gameObjectPtr->getScale();
        const float* sourceVertices = vertices.data();
        std::vector<float> scaledVertices;
        if (false == scale.positionEquals(Ogre::Vector3::UNIT_SCALE, 1e-5f))
        {
            scaledVertices.resize(vertices.size());
            for (size_t i = 0; i + 2u < vertices.size(); i += 3u)
            {
                scaledVertices[i] = vertices[i] * scale.x;
                scaledVertices[i + 1u] = vertices[i + 1u] * scale.y;
                scaledVertices[i + 2u] = vertices[i + 2u] * scale.z;
            }
            sourceVertices = scaledVertices.data();
        }

        const unsigned int categoryId = this->gameObjectPtr->getCategoryId();
        OgreNewt::CollisionPtr collision(new OgreNewt::CollisionPrimitives::TreeCollision(world, static_cast<int>(vertices.size() / 3u), static_cast<int>(indices.size()), sourceVertices, indices.data(), optimize, categoryId));

        OgreNewt::Body* body = new OgreNewt::Body(world, this->gameObjectPtr->getSceneManager(), collision, true);
        body->setPositionOrientation(this->lodCollisionPlanetPosition, this->lodCollisionPlanetOrientation);
        body->setCollidable(true);
        body->setAutoSleep(1);

        // Same category and material group as the PhysicsArtifact body (ray category filters, gravity, contact callbacks)
        body->setType(categoryId);
        body->setMaterialGroupID(AppStateManager::getSingletonPtr()->getGameObjectController()->getMaterialID(this->gameObjectPtr.get(), world));

        auto physicsArtifactCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsArtifactComponent>());
        if (nullptr != physicsArtifactCompPtr)
        {
            body->setUserData(OgreNewt::Any(dynamic_cast<PhysicsComponent*>(physicsArtifactCompPtr.get())));
        }
        return body;
    }

    OgreNewt::Body* PlanetTerraComponent::lodCreateBaseBody(void)
    {
        const int segH = this->lodSegH;
        const int segV = this->lodSegV;
        const std::vector<float>& heights = this->lodCoarseHeights;
        if (segH <= 0 || segV <= 0 || heights.size() < static_cast<size_t>(segH + 1) * static_cast<size_t>(segV + 1))
        {
            return nullptr;
        }

        const Ogre::Real radius = this->lodRadius;
        // Below everything the detail noise and the smooth interpolation can do around a vertex
        const Ogre::Real margin = this->lodFineMargin() + 2.0f;
        auto at = [&heights, segH, segV](int v, int h) -> float
        {
            v = std::max(0, std::min(v, segV));
            h = ((h % segH) + segH) % segH; // column segH duplicates column 0
            return heights[static_cast<size_t>(v) * static_cast<size_t>(segH + 1) + static_cast<size_t>(h)];
        };

        // Spacing of the 64x64 rows: a vertex this far outside a cave footprint still carries triangles over it
        const Ogre::Real cellMetres = Ogre::Math::PI * radius / static_cast<Ogre::Real>(segV);

        // Only array lookups (no noise, no interpolation): each vertex at the lowest half-way height
        // towards its 8 neighbours, minus the margin. Cheap enough for one frame.
        std::vector<float> vertices;
        vertices.reserve(static_cast<size_t>(segH + 1) * static_cast<size_t>(segV + 1) * 3u);
        for (int v = 0; v <= segV; ++v)
        {
            const Ogre::Real phi = static_cast<Ogre::Real>(v) / static_cast<Ogre::Real>(segV) * Ogre::Math::PI;
            for (int h = 0; h <= segH; ++h)
            {
                const Ogre::Real theta = static_cast<Ogre::Real>(h) / static_cast<Ogre::Real>(segH) * Ogre::Math::TWO_PI;
                const Ogre::Vector3 dir(std::sin(phi) * std::cos(theta), std::cos(phi), std::sin(phi) * std::sin(theta));

                const float own = at(v, h);
                float minHeight = own;
                for (int dv = -1; dv <= 1; ++dv)
                {
                    for (int dh = -1; dh <= 1; ++dh)
                    {
                        minHeight = std::min(minHeight, 0.5f * (own + at(v + dv, h + dh)));
                    }
                }

                // Below cave footprints the hull goes deeper, so it never blocks a cave
                Ogre::Real caveDrop = 0.0f;
                for (const auto& entry : this->surfaceHoles)
                {
                    const SurfaceHole& hole = entry.second;
                    if (hole.depth <= 0.0f)
                    {
                        continue;
                    }
                    const Ogre::Real arc = std::acos(Ogre::Math::Clamp(dir.dotProduct(hole.centreDir), -1.0f, 1.0f)) * radius;
                    if (arc <= hole.footprintRadius + cellMetres * 1.5f)
                    {
                        caveDrop = std::max(caveDrop, hole.depth);
                    }
                }

                const Ogre::Vector3 position = dir * (radius + minHeight - margin - caveDrop);
                vertices.push_back(position.x);
                vertices.push_back(position.y);
                vertices.push_back(position.z);
            }
        }

        // Same triangles as PlanetTerra::generateBaseSphere (CCW from outside); degenerate pole triangles are skipped by Newton
        std::vector<int> indices;
        indices.reserve(static_cast<size_t>(segH) * static_cast<size_t>(segV) * 6u);
        for (int v = 0; v < segV; ++v)
        {
            for (int h = 0; h < segH; ++h)
            {
                const int tl = v * (segH + 1) + h;
                const int tr = tl + 1;
                const int bl = (v + 1) * (segH + 1) + h;
                const int br = bl + 1;
                indices.push_back(tl);
                indices.push_back(tr);
                indices.push_back(bl);
                indices.push_back(tr);
                indices.push_back(br);
                indices.push_back(bl);
            }
        }

        return this->lodCreateStaticBody(vertices, indices, false);
    }

    namespace
    {
        // Shore wall: invisible vertical collision fence along the coast line, so characters stop at the water
        // instead of walking into the sea (no swimming on planets). Settings come from a PlanetOceanComponent on
        // the same game object, read through its attributes (no link dependency between the two plugins).
        struct ShoreWallSettings
        {
            bool enabled = false;
            Ogre::Real level = 0.0f;  // planet-local radius of the fence line (sea level - wading depth)
            Ogre::Real height = 0.0f; // fence height above the coast line
        };

        ShoreWallSettings lodGetShoreWallSettings(GameObject* gameObject)
        {
            ShoreWallSettings settings;
            if (nullptr == gameObject)
            {
                return settings;
            }

            for (auto& component : *gameObject->getComponents())
            {
                GameObjectCompPtr componentPtr = std::get<COMPONENT>(component);
                if (nullptr == componentPtr || "PlanetOceanComponent" != componentPtr->getClassName())
                {
                    continue;
                }

                Variant* activatedAttribute = componentPtr->getAttribute("Activated");
                Variant* wallAttribute = componentPtr->getAttribute("Shore Wall");
                Variant* radiusAttribute = componentPtr->getAttribute("Radius");
                Variant* wadingAttribute = componentPtr->getAttribute("Shore Wall Wading Depth");
                Variant* heightAttribute = componentPtr->getAttribute("Shore Wall Height");
                if (nullptr == wallAttribute || nullptr == radiusAttribute || nullptr == wadingAttribute || nullptr == heightAttribute)
                {
                    continue;
                }
                if ((nullptr != activatedAttribute && false == activatedAttribute->getBool()) || false == wallAttribute->getBool())
                {
                    continue;
                }

                settings.enabled = true;
                settings.level = radiusAttribute->getReal() - std::max(0.0f, wadingAttribute->getReal());
                settings.height = std::max(0.5f, heightAttribute->getReal());
                return settings;
            }
            return settings;
        }

        // Marching squares over the tile grid: every quad edge whose ends lie on different sides of the fence line
        // gives a crossing point; 2 crossings = one fence segment, 4 (saddle) = two. Shared tile borders use the same
        // vertices, so the fence is continuous over tiles. Each segment becomes two vertical one-way quads (facing the land) from
        // 1 m below the ground up to the fence height.
        void lodAppendShoreWall(std::vector<float>& vertices, std::vector<int>& indices, int vertsPerEdge, const ShoreWallSettings& settings)
        {
            const int quadsPerEdge = vertsPerEdge - 1;
            const size_t gridVertexCount = static_cast<size_t>(vertsPerEdge) * static_cast<size_t>(vertsPerEdge);
            if (vertices.size() < gridVertexCount * 3u)
            {
                return;
            }

            auto positionAt = [&vertices, vertsPerEdge](int i, int j) -> Ogre::Vector3
            {
                const size_t index = (static_cast<size_t>(j) * static_cast<size_t>(vertsPerEdge) + static_cast<size_t>(i)) * 3u;
                return Ogre::Vector3(vertices[index], vertices[index + 1u], vertices[index + 2u]);
            };

            // One fence segment per crossing of the fence line; landSide = horizontal direction from the water towards the land
            struct WallSegment
            {
                Ogre::Vector3 first;
                Ogre::Vector3 second;
                Ogre::Vector3 landSide;
            };
            std::vector<WallSegment> segments;

            for (int j = 0; j < quadsPerEdge; ++j)
            {
                for (int i = 0; i < quadsPerEdge; ++i)
                {
                    // Corners in cyclic order: (i,j) (i+1,j) (i+1,j+1) (i,j+1)
                    const Ogre::Vector3 corners[4] = {positionAt(i, j), positionAt(i + 1, j), positionAt(i + 1, j + 1), positionAt(i, j + 1)};
                    Ogre::Real radii[4];
                    int wetCount = 0;
                    Ogre::Vector3 wetSum = Ogre::Vector3::ZERO;
                    Ogre::Vector3 drySum = Ogre::Vector3::ZERO;
                    for (int c = 0; c < 4; ++c)
                    {
                        radii[c] = corners[c].length();
                        if (radii[c] < settings.level)
                        {
                            ++wetCount;
                            wetSum += corners[c];
                        }
                        else
                        {
                            drySum += corners[c];
                        }
                    }
                    if (0 == wetCount || 4 == wetCount)
                    {
                        continue;
                    }

                    Ogre::Vector3 crossings[4];
                    int crossingCount = 0;
                    for (int e = 0; e < 4; ++e)
                    {
                        const int a = e;
                        const int b = (e + 1) % 4;
                        const bool wetA = radii[a] < settings.level;
                        const bool wetB = radii[b] < settings.level;
                        if (wetA == wetB)
                        {
                            continue;
                        }
                        const Ogre::Real denominator = radii[b] - radii[a];
                        const Ogre::Real t = std::fabs(denominator) > 1e-6f ? Ogre::Math::Clamp((settings.level - radii[a]) / denominator, 0.0f, 1.0f) : 0.5f;
                        crossings[crossingCount++] = corners[a] + (corners[b] - corners[a]) * t;
                    }

                    // From the wet corners towards the dry corners, in the ground plane
                    const Ogre::Vector3 up = (corners[0] + corners[2]).normalisedCopy();
                    Ogre::Vector3 landSide = drySum / static_cast<Ogre::Real>(4 - wetCount) - wetSum / static_cast<Ogre::Real>(wetCount);
                    landSide -= up * landSide.dotProduct(up);

                    auto addSegment = [&segments, &landSide, &up](const Ogre::Vector3& p0, const Ogre::Vector3& p1)
                    {
                        Ogre::Vector3 along = p1 - p0;
                        if (along.squaredLength() < 1e-6f)
                        {
                            return;
                        }
                        along.normalise();
                        // Perpendicular to the segment, on the land side
                        Ogre::Vector3 side = up.crossProduct(along);
                        side.normalise();
                        if (side.dotProduct(landSide) < 0.0f)
                        {
                            side = -side;
                        }
                        segments.push_back({p0, p1, side});
                    };

                    if (2 == crossingCount)
                    {
                        addSegment(crossings[0], crossings[1]);
                    }
                    else if (4 == crossingCount)
                    {
                        addSegment(crossings[0], crossings[1]);
                        addSegment(crossings[2], crossings[3]);
                    }
                }
            }

            // One-way fence: the faces only point to the land side. Newton ignores contacts from behind a mesh face, so a character
            // coming from the land is stopped, but one that got into the water anyway (jumped, pushed) can walk back out.
            // (The old fence had both windings on the same plane: the two opposite contact normals cancelled each other, so a jump
            // against it went through, and then the fence held the character in the water.)
            // Two layers, the second 0.5 m further out: a fast character that pushes through the first layer is stopped by the second.
            const Ogre::Real layerOffsets[2] = {0.0f, 0.5f};
            for (const WallSegment& segment : segments)
            {
                const Ogre::Vector3 up0 = segment.first.normalisedCopy();
                const Ogre::Vector3 up1 = segment.second.normalisedCopy();

                for (const Ogre::Real layerOffset : layerOffsets)
                {
                    const Ogre::Vector3 shift = -segment.landSide * layerOffset;
                    const Ogre::Vector3 p0 = segment.first + shift;
                    const Ogre::Vector3 p1 = segment.second + shift;
                    const Ogre::Vector3 wall[4] = {p0 - up0, p1 - up1, p1 + up1 * settings.height, p0 + up0 * settings.height};

                    const int base = static_cast<int>(vertices.size() / 3u);
                    for (int c = 0; c < 4; ++c)
                    {
                        vertices.push_back(wall[c].x);
                        vertices.push_back(wall[c].y);
                        vertices.push_back(wall[c].z);
                    }

                    // Winding so that the face normal points to the land
                    const Ogre::Vector3 faceNormal = (wall[1] - wall[0]).crossProduct(wall[2] - wall[0]);
                    if (faceNormal.dotProduct(segment.landSide) >= 0.0f)
                    {
                        indices.push_back(base + 0);
                        indices.push_back(base + 1);
                        indices.push_back(base + 2);
                        indices.push_back(base + 0);
                        indices.push_back(base + 2);
                        indices.push_back(base + 3);
                    }
                    else
                    {
                        indices.push_back(base + 0);
                        indices.push_back(base + 2);
                        indices.push_back(base + 1);
                        indices.push_back(base + 0);
                        indices.push_back(base + 3);
                        indices.push_back(base + 2);
                    }
                }
            }
        }
    }

    OgreNewt::Body* PlanetTerraComponent::lodCreateTileBody(uint64_t key)
    {
        int face, level, x, y;
        lodSplitKey(key, face, level, x, y);

        const Ogre::Real radius = this->lodRadius;
        const int n = 1 << level;
        const Ogre::Real s0 = -1.0f + 2.0f * static_cast<Ogre::Real>(x) / static_cast<Ogre::Real>(n);
        const Ogre::Real t0 = -1.0f + 2.0f * static_cast<Ogre::Real>(y) / static_cast<Ogre::Real>(n);
        const Ogre::Real ds = 2.0f / static_cast<Ogre::Real>(n) / static_cast<Ogre::Real>(LOD_QUADS);

        // Exactly the vertices of the visible chunk of this key (same craters: same level -> same crater min radius)
        const Ogre::Real quadMetres = radius * Ogre::Math::HALF_PI / static_cast<Ogre::Real>(n) / static_cast<Ogre::Real>(LOD_QUADS);
        std::vector<Ogre::Vector3> dirs;
        dirs.reserve(static_cast<size_t>(LOD_VERTS) * LOD_VERTS);
        std::vector<Ogre::Vector3> borderDirs;
        borderDirs.reserve(4u * static_cast<size_t>(LOD_VERTS));
        for (int j = 0; j <= LOD_QUADS; ++j)
        {
            for (int i = 0; i <= LOD_QUADS; ++i)
            {
                dirs.push_back(lodFaceToDirection(face, s0 + static_cast<Ogre::Real>(i) * ds, t0 + static_cast<Ogre::Real>(j) * ds));
                if (0 == i || 0 == j || LOD_QUADS == i || LOD_QUADS == j)
                {
                    borderDirs.push_back(dirs.back());
                }
            }
        }

        std::vector<CraterInstance> craters;
        this->lodCraterGather(borderDirs.data(), borderDirs.size(), lodCraterMinRadius(quadMetres), craters);

        const std::shared_ptr<const CityOccupancyGrid> flattenGrid = std::atomic_load(&this->cityOccupancy);

        std::vector<float> vertices;
        vertices.reserve(static_cast<size_t>(LOD_VERTS) * LOD_VERTS * 3u);
        for (const Ogre::Vector3& dir : dirs)
        {
            const Ogre::Vector3 position = dir * (radius + this->lodApplyCityFlatten(flattenGrid.get(), dir, this->lodCanyonApply(dir, this->lodCoarseHeight(dir)) + this->lodDetailHeight(dir) + this->lodCraterHeightFromList(dir, craters)));
            vertices.push_back(position.x);
            vertices.push_back(position.y);
            vertices.push_back(position.z);
        }

        // Cave entrances: the same quads as in the visible chunk are left out
        std::vector<const SurfaceHole*> holes;
        this->lodGatherHoles(lodFaceToDirection(face, s0 + ds * static_cast<Ogre::Real>(LOD_QUADS) * 0.5f, t0 + ds * static_cast<Ogre::Real>(LOD_QUADS) * 0.5f), Ogre::Math::HALF_PI / static_cast<Ogre::Real>(n) * 0.75f, holes);

        std::vector<int> indices;
        indices.reserve(static_cast<size_t>(LOD_QUADS) * LOD_QUADS * 6u);
        for (int j = 0; j < LOD_QUADS; ++j)
        {
            for (int i = 0; i < LOD_QUADS; ++i)
            {
                if (false == holes.empty())
                {
                    const size_t q = static_cast<size_t>(j) * LOD_VERTS + static_cast<size_t>(i);
                    if (true == this->lodQuadInHoles(holes, dirs[q], dirs[q + 1u], dirs[q + LOD_VERTS], dirs[q + LOD_VERTS + 1u]))
                    {
                        continue;
                    }
                }
                const int a = j * LOD_VERTS + i;
                const int b = a + 1;
                const int c = a + LOD_VERTS;
                const int d = c + 1;
                indices.push_back(a);
                indices.push_back(b);
                indices.push_back(c);
                indices.push_back(b);
                indices.push_back(d);
                indices.push_back(c);
            }
        }

        // Invisible fence along the coast line (PlanetOceanComponent "Shore Wall")
        const ShoreWallSettings shoreWall = lodGetShoreWallSettings(this->gameObjectPtr.get());
        if (true == shoreWall.enabled)
        {
            lodAppendShoreWall(vertices, indices, LOD_VERTS, shoreWall);
        }

        return this->lodCreateStaticBody(vertices, indices, false);
    }

    void PlanetTerraComponent::lodDestroyBodies(std::vector<OgreNewt::Body*>& bodies)
    {
        if (true == bodies.empty())
        {
            return;
        }

        // Like PhysicsComponent::destroyBody: wait once for the running Newton update, then delete
        OgreNewt::World* world = nullptr != AppStateManager::getSingletonPtr()->getOgreNewtModule() ? AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt() : nullptr;
        if (nullptr != world && false == world->isShuttingDown())
        {
            world->Sync();
        }

        for (OgreNewt::Body* body : bodies)
        {
            if (nullptr == body)
            {
                continue;
            }
            boost::shared_ptr<EventDataDeleteBody> deleteBodyEvent(boost::make_shared<EventDataDeleteBody>(body));
            AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(deleteBodyEvent);

            body->removeDestructorCallback();
            body->setUserData(OgreNewt::Any(nullptr));
            delete body;
        }
        bodies.clear();
    }

    void PlanetTerraComponent::lodDestroyCollision(bool reactivateArtifact)
    {
        std::vector<OgreNewt::Body*> bodies;
        bodies.reserve(this->lodCollisionTiles.size() + 1u);
        for (auto& entry : this->lodCollisionTiles)
        {
            bodies.push_back(entry.second);
        }
        this->lodCollisionTiles.clear();

        // The PhysicsArtifact hull comes back BEFORE the base hull goes, so nothing falls through
        if (true == reactivateArtifact && true == this->lodArtifactDeactivated)
        {
            auto physicsArtifactCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsArtifactComponent>());
            if (nullptr != physicsArtifactCompPtr)
            {
                physicsArtifactCompPtr->setActivated(true);
            }
            this->lodArtifactDeactivated = false;
        }

        if (nullptr != this->lodBaseBody)
        {
            bodies.push_back(this->lodBaseBody);
            this->lodBaseBody = nullptr;
        }
        for (auto& entry : this->undergroundCollisions)
        {
            if (nullptr != entry.second.body)
            {
                bodies.push_back(entry.second.body);
                entry.second.body = nullptr;
            }
        }

        this->lodDestroyBodies(bodies);
        this->lodStationaryFrames = 0;
    }

    void PlanetTerraComponent::lodUpdateCollision(const Ogre::Vector3& cameraLocal)
    {
        auto physicsArtifactCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsArtifactComponent>());
        if (nullptr == physicsArtifactCompPtr || nullptr == AppStateManager::getSingletonPtr()->getOgreNewtModule())
        {
            return;
        }

        const Ogre::Real distance = this->lodCollisionDistance->getReal();
        if (distance <= 0.0f)
        {
            this->lodDestroyCollision(true);
            return;
        }

        // Static bodies: destroyed as soon as the planet moves (orbit, teleport), built again when it stands still
        const Ogre::Vector3 planetPosition = this->gameObjectPtr->getPosition();
        const Ogre::Quaternion planetOrientation = this->gameObjectPtr->getOrientation();
        // Ogre::Quaternion::equals measures acos(2 d^2 - 1). The planet orientation is the product of the universe frame and the axial
        // rotation and therefore never exactly unit length: equals then reports ~0.05 deg even against the SAME quaternion. After a free
        // flight (universe frame orientation not identity) the landed planet counted as moving every frame (log: planetMovedFrames 240/240,
        // lastMove 0 m 0 deg), so the collision was never built. The angle is taken from the normalised relative rotation instead.
        const Ogre::Quaternion relativeOrientation = this->lodCollisionPlanetOrientation.Inverse() * planetOrientation;
        const Ogre::Real relativeLength = Ogre::Math::Sqrt(relativeOrientation.Norm());
        const Ogre::Real relativeSinHalfAngle = relativeLength > 1e-6f ? Ogre::Vector3(relativeOrientation.x, relativeOrientation.y, relativeOrientation.z).length() / relativeLength : 1.0f;
        const bool planetRotated = relativeSinHalfAngle > Ogre::Math::Sin(Ogre::Radian(Ogre::Degree(0.005f)));
        const bool planetMoved = planetPosition.squaredDistance(this->lodCollisionPlanetPosition) > 1e-4f || true == planetRotated;
        if (true == planetMoved)
        {
            if (nullptr != this->lodBaseBody || false == this->lodCollisionTiles.empty() || true == this->lodArtifactDeactivated)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetTerraComponent] Collision diag '" + this->gameObjectPtr->getName() + "': planet moved " +
                                                                                        Ogre::StringConverter::toString(planetPosition.distance(this->lodCollisionPlanetPosition)) + " m (rotated " + (true == planetRotated ? "yes" : "no") + "), " +
                                                                                        Ogre::StringConverter::toString(this->lodCollisionTiles.size()) + " exact tiles and the base hull destroyed, PhysicsArtifact hull active again.");
                this->lodDestroyCollision(true);
            }
            this->lodCollisionPlanetPosition = planetPosition;
            this->lodCollisionPlanetOrientation = planetOrientation;
            this->lodStationaryFrames = 0;
            return;
        }

        // Only for the planet the camera is on / close to. All other planets keep their PhysicsArtifact hull
        // (otherwise every planet whose orbit stands still for a moment would build and destroy hulls).
        const Ogre::Real radius = this->lodRadius;
        const Ogre::Real cameraDistance = cameraLocal.length();
        if (cameraDistance < 1e-3f)
        {
            return;
        }
        const Ogre::Vector3 cameraDir = cameraLocal / cameraDistance;
        const Ogre::Real altitude = cameraDistance - (radius + this->getLodSurfaceHeight(cameraDir));
        const Ogre::Real activationAltitude = std::max(300.0f, distance * 2.0f);
        if (altitude > activationAltitude * 1.25f)
        {
            if (nullptr != this->lodBaseBody || false == this->lodCollisionTiles.empty() || true == this->lodArtifactDeactivated)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[PlanetTerraComponent] Collision diag '" + this->gameObjectPtr->getName() + "': camera altitude " + Ogre::StringConverter::toString(altitude) + " m, LOD collision destroyed.");
                this->lodDestroyCollision(true);
            }
            this->lodStationaryFrames = 0;
            return;
        }

        // Standing still for a while first (~0.25 s): Universum pauses the orbit when landing, then teleports
        if (this->lodStationaryFrames < 30)
        {
            if (altitude <= activationAltitude)
            {
                ++this->lodStationaryFrames;
            }
            return;
        }

        // 1) Base hull (a bit below the visible surface everywhere). The PhysicsArtifact body stays in the world
        //    until the exact tiles under the camera exist (step 3), so nothing standing on the planet drops.
        if (nullptr == this->lodBaseBody)
        {
            this->lodBaseBody = this->lodCreateBaseBody();
            this->lodCollisionHoleVersion = this->surfaceHoleVersion;
            return; // one big Newton build per frame
        }
        // Cave entrances changed: new base hull (deeper below the caves) first, then the old one goes
        if (this->lodCollisionHoleVersion != this->surfaceHoleVersion)
        {
            OgreNewt::Body* newBaseBody = this->lodCreateBaseBody();
            if (nullptr != newBaseBody)
            {
                std::vector<OgreNewt::Body*> old{this->lodBaseBody};
                this->lodBaseBody = newBaseBody;
                this->lodDestroyBodies(old);
            }
            this->lodCollisionHoleVersion = this->surfaceHoleVersion;
            return;
        }

        // Caves and other underground meshes near the camera
        this->lodUpdateUndergroundBodies(cameraLocal, distance);

        // 2) Exact tiles of the finest level around the camera
        const int level = this->lodMaxDepth;
        const Ogre::Real edge = radius * Ogre::Math::HALF_PI / static_cast<Ogre::Real>(1 << level);
        const Ogre::Real step = std::max(1.0f, edge * 0.5f);

        std::unordered_set<uint64_t> wanted;
        std::unordered_set<uint64_t> keep;
        std::vector<uint64_t> wantedOrdered;
        if (altitude < distance * 1.5f)
        {
            const Ogre::Vector3 tangentA = cameraDir.perpendicular().normalisedCopy();
            const Ogre::Vector3 tangentB = cameraDir.crossProduct(tangentA).normalisedCopy();
            const Ogre::Real keepDistance = distance * 1.5f;
            const int k = static_cast<int>(std::ceil(keepDistance / step));
            for (int a = -k; a <= k; ++a)
            {
                for (int b = -k; b <= k; ++b)
                {
                    const Ogre::Real planar = std::sqrt(static_cast<Ogre::Real>(a * a + b * b)) * step;
                    if (planar > keepDistance)
                    {
                        continue;
                    }
                    const Ogre::Vector3 dir = (cameraDir + tangentA * (static_cast<Ogre::Real>(a) * step / radius) + tangentB * (static_cast<Ogre::Real>(b) * step / radius)).normalisedCopy();
                    const uint64_t key = lodDirectionToKey(dir, level);
                    keep.insert(key);
                    if (altitude < distance && planar <= distance && wanted.insert(key).second)
                    {
                        wantedOrdered.push_back(key); // a, b loops run outwards-in-rows; good enough, max 1 per frame
                    }
                }
            }
        }

        // Destroy tiles out of the keep radius (hysteresis 1.5x)
        std::vector<OgreNewt::Body*> remove;
        for (auto it = this->lodCollisionTiles.begin(); it != this->lodCollisionTiles.end();)
        {
            if (keep.find(it->first) == keep.end())
            {
                remove.push_back(it->second);
                it = this->lodCollisionTiles.erase(it);
            }
            else
            {
                ++it;
            }
        }
        this->lodDestroyBodies(remove);

        // Heights changed (city flatten areas): the remaining tiles are replaced in place, the new body exists before the old one goes
        if (this->lodCollisionHeightVersion != this->lodHeightVersion)
        {
            std::vector<OgreNewt::Body*> stale;
            stale.reserve(this->lodCollisionTiles.size());
            for (auto& entry : this->lodCollisionTiles)
            {
                OgreNewt::Body* body = this->lodCreateTileBody(entry.first);
                if (nullptr != body)
                {
                    stale.push_back(entry.second);
                    entry.second = body;
                }
            }
            this->lodDestroyBodies(stale);
            this->lodCollisionHeightVersion = this->lodHeightVersion;
        }

        // 3) Missing tiles, nearest to the camera first. The first time (right after landing) the 9 nearest
        //    are built at once, so the ground under the player is exact before the artifact hull leaves; later 1 per frame.
        std::vector<std::pair<Ogre::Real, uint64_t>> missing;
        for (const uint64_t key : wantedOrdered)
        {
            if (this->lodCollisionTiles.find(key) != this->lodCollisionTiles.end())
            {
                continue;
            }
            int face, keyLevel, x, y;
            lodSplitKey(key, face, keyLevel, x, y);
            const Ogre::Real invN = 1.0f / static_cast<Ogre::Real>(1 << keyLevel);
            const Ogre::Vector3 center = lodFaceToDirection(face, -1.0f + (2.0f * static_cast<Ogre::Real>(x) + 1.0f) * invN, -1.0f + (2.0f * static_cast<Ogre::Real>(y) + 1.0f) * invN) * radius;
            missing.emplace_back(center.squaredDistance(cameraLocal), key);
        }
        const size_t tileBudget = false == this->lodArtifactDeactivated ? 9u : 1u;
        if (missing.size() > tileBudget)
        {
            std::partial_sort(missing.begin(), missing.begin() + tileBudget, missing.end(),
                [](const std::pair<Ogre::Real, uint64_t>& a, const std::pair<Ogre::Real, uint64_t>& b)
                {
                    return a.first < b.first;
                });
            missing.resize(tileBudget);
        }
        for (const auto& entry : missing)
        {
            OgreNewt::Body* body = this->lodCreateTileBody(entry.second);
            if (nullptr != body)
            {
                this->lodCollisionTiles[entry.second] = body;
            }
            else
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetTerraComponent] Collision diag '" + this->gameObjectPtr->getName() + "': exact tile " +
                                                                                        Ogre::StringConverter::toString(static_cast<unsigned long>(entry.second)) + " could NOT be created (" +
                                                                                        Ogre::StringConverter::toString(Ogre::Math::Sqrt(entry.first)) + " m from the camera).");
            }
        }

        // Diagnostic, about once per second: is there an exact tile under the camera?
        static unsigned int collisionDiagCounter = 0u;
        if (++collisionDiagCounter >= 120u)
        {
            collisionDiagCounter = 0u;
            const uint64_t keyBelowCamera = lodDirectionToKey(cameraDir, level);
            const bool tileBelowCamera = this->lodCollisionTiles.find(keyBelowCamera) != this->lodCollisionTiles.end();
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetTerraComponent] Collision diag '" + this->gameObjectPtr->getName() + "': camera altitude " + Ogre::StringConverter::toString(altitude) + " m, exact tiles " +
                                                                                    Ogre::StringConverter::toString(this->lodCollisionTiles.size()) + " (wanted " + Ogre::StringConverter::toString(wanted.size()) + "), tile below camera " +
                                                                                    (true == tileBelowCamera ? "exists" : "MISSING") + ", base hull " + (nullptr != this->lodBaseBody ? "yes" : "no") + ", PhysicsArtifact hull " +
                                                                                    (true == this->lodArtifactDeactivated ? "off" : "on") + ".");
        }

        // 4) Now the PhysicsArtifact hull (64x64, does not match the visible surface) leaves the world
        if (false == this->lodArtifactDeactivated)
        {
            physicsArtifactCompPtr->setActivated(false);
            this->lodArtifactDeactivated = true;
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                "[PlanetTerraComponent] LOD collision active for '" + this->gameObjectPtr->getName() + "': base hull below the surface + " + Ogre::StringConverter::toString(this->lodCollisionTiles.size()) + " exact tiles around the camera.");
        }
    }

    // =========================================================================
    //  Surface holes (cave entrances) and underground collision
    // =========================================================================

    void PlanetTerraComponent::setSurfaceHole(unsigned long id, const Ogre::Vector3& centreDirLocal, const Ogre::Vector3& axisULocal, Ogre::Real halfU, Ogre::Real halfV, Ogre::Real footprintRadius, Ogre::Real depth, Ogre::Real skirtMargin,
        bool keepBorderQuads)
    {
        if (centreDirLocal.squaredLength() < 1e-12f)
        {
            return;
        }
        SurfaceHole hole;
        hole.centreDir = centreDirLocal.normalisedCopy();
        // axisU in the tangent plane of the centre
        Ogre::Vector3 axisU = axisULocal - hole.centreDir * hole.centreDir.dotProduct(axisULocal);
        if (axisU.squaredLength() < 1e-12f)
        {
            axisU = hole.centreDir.perpendicular();
        }
        hole.axisU = axisU.normalisedCopy();
        hole.axisV = hole.centreDir.crossProduct(hole.axisU).normalisedCopy();
        hole.halfU = std::max(0.1f, halfU);
        hole.halfV = std::max(0.1f, halfV);
        hole.footprintRadius = std::max(0.0f, footprintRadius);
        hole.depth = std::max(0.0f, depth);
        hole.skirtMargin = std::max(0.0f, skirtMargin);
        hole.keepBorderQuads = keepBorderQuads;
        auto previous = this->surfaceHoles.find(id);
        if (previous != this->surfaceHoles.end())
        {
            const SurfaceHole old = previous->second;
            this->surfaceHoles[id] = hole;
            this->lodInvalidateHoleArea(old);
        }
        else
        {
            this->surfaceHoles[id] = hole;
        }
        ++this->surfaceHoleVersion;
        this->lodInvalidateHoleArea(hole);
    }

    void PlanetTerraComponent::removeSurfaceHole(unsigned long id)
    {
        auto found = this->surfaceHoles.find(id);
        if (found == this->surfaceHoles.end())
        {
            return;
        }
        const SurfaceHole old = found->second;
        this->surfaceHoles.erase(found);
        ++this->surfaceHoleVersion;
        this->lodInvalidateHoleArea(old);
    }

    void PlanetTerraComponent::lodInvalidateHoleArea(const SurfaceHole& hole)
    {
        if (false == this->lodRunning)
        {
            return;
        }
        const Ogre::Real radius = std::max(1.0f, this->lodRadius);
        const Ogre::Real holeAngle = this->lodHoleReachAngle(hole, radius);

        // True if the chunk / tile of this key can contain quads of the hole
        auto touches = [&hole, holeAngle](uint64_t key) -> bool
        {
            int face, level, x, y;
            lodSplitKey(key, face, level, x, y);
            const int n = 1 << level;
            const Ogre::Real half = 1.0f / static_cast<Ogre::Real>(n);
            const Ogre::Real s = -1.0f + (2.0f * static_cast<Ogre::Real>(x) + 1.0f) * half;
            const Ogre::Real t = -1.0f + (2.0f * static_cast<Ogre::Real>(y) + 1.0f) * half;
            const Ogre::Vector3 centre = lodFaceToDirection(face, s, t);
            // Angle from the chunk centre to its corners (a bit more for the cube distortion)
            const Ogre::Real chunkAngle = Ogre::Math::HALF_PI * half * 0.75f * 1.5f;
            const Ogre::Real between = std::acos(Ogre::Math::Clamp(centre.dotProduct(hole.centreDir), -1.0f, 1.0f));
            return between <= chunkAngle + holeAngle + 1e-4f;
        };

        // Chunks: marked stale, rebuilt in place by the normal LOD update (old mesh stays visible until the new one is ready)
        const unsigned int staleVersion = this->lodHeightVersion - 1u;
        for (auto& entry : this->lodChunks)
        {
            if (true == touches(entry.first))
            {
                entry.second.builtVersion = staleVersion;
                entry.second.pendingVersion = staleVersion;
            }
        }
        this->lodSelectionRequested = true;

        // Collision tiles: the new body exists before the old one goes
        std::vector<OgreNewt::Body*> stale;
        for (auto& entry : this->lodCollisionTiles)
        {
            if (false == touches(entry.first))
            {
                continue;
            }
            OgreNewt::Body* body = this->lodCreateTileBody(entry.first);
            if (nullptr != body)
            {
                stale.push_back(entry.second);
                entry.second = body;
            }
        }
        this->lodDestroyBodies(stale);
    }

    bool PlanetTerraComponent::isInSurfaceHole(const Ogre::Vector3& dirLocal) const
    {
        if (true == this->surfaceHoles.empty() || dirLocal.squaredLength() < 1e-12f)
        {
            return false;
        }
        const Ogre::Vector3 dir = dirLocal.normalisedCopy();
        std::vector<const SurfaceHole*> holes;
        this->lodGatherHoles(dir, 0.0f, holes);
        return this->lodPointInHoles(holes, dir);
    }

    bool PlanetTerraComponent::isNearSurfaceHole(const Ogre::Vector3& dirLocal, Ogre::Real distance) const
    {
        if (true == this->surfaceHoles.empty() || dirLocal.squaredLength() < 1e-12f)
        {
            return false;
        }
        const Ogre::Vector3 dir = dirLocal.normalisedCopy();
        std::vector<const SurfaceHole*> holes;
        this->lodGatherHoles(dir, std::max(0.0f, distance) / std::max(1.0f, true == this->lodRunning ? this->lodRadius : (nullptr != this->planet ? this->planet->getRadius() : this->radius->getReal())), holes);
        return false == holes.empty();
    }

    unsigned int PlanetTerraComponent::getSurfaceHoleVersion(void) const
    {
        return this->surfaceHoleVersion;
    }

    unsigned int PlanetTerraComponent::getSurfaceHoleCount(void) const
    {
        return static_cast<unsigned int>(this->surfaceHoles.size());
    }

    void PlanetTerraComponent::lodGatherHoles(const Ogre::Vector3& centreDir, Ogre::Real angle, std::vector<const SurfaceHole*>& outHoles) const
    {
        outHoles.clear();
        if (true == this->surfaceHoles.empty())
        {
            return;
        }
        const Ogre::Real radius = std::max(1.0f, true == this->lodRunning ? this->lodRadius : (nullptr != this->planet ? this->planet->getRadius() : this->radius->getReal()));
        for (const auto& entry : this->surfaceHoles)
        {
            const SurfaceHole& hole = entry.second;
            const Ogre::Real holeAngle = this->lodHoleReachAngle(hole, radius);
            const Ogre::Real between = std::acos(Ogre::Math::Clamp(centreDir.dotProduct(hole.centreDir), -1.0f, 1.0f));
            if (between <= angle + holeAngle + 1e-4f)
            {
                outHoles.push_back(&hole);
            }
        }
    }

    Ogre::Real PlanetTerraComponent::lodHoleReachAngle(const SurfaceHole& hole, Ogre::Real radius) const
    {
        const Ogre::Real reachU = hole.halfU + hole.skirtMargin;
        const Ogre::Real reachV = hole.halfV + hole.skirtMargin;
        return std::sqrt(reachU * reachU + reachV * reachV) / std::max(1.0f, radius);
    }

    bool PlanetTerraComponent::lodPointInHoles(const std::vector<const SurfaceHole*>& holes, const Ogre::Vector3& dir, Ogre::Real margin) const
    {
        const Ogre::Real radius = std::max(1.0f, true == this->lodRunning ? this->lodRadius : (nullptr != this->planet ? this->planet->getRadius() : this->radius->getReal()));
        for (const SurfaceHole* hole : holes)
        {
            if (dir.dotProduct(hole->centreDir) <= 0.0f)
            {
                continue;
            }
            // Distance in the tangent plane of the hole centre, in metres
            const Ogre::Vector3 offset = (dir - hole->centreDir) * radius;
            // margin < 0: the skirt margin of each hole
            const Ogre::Real grow = margin < 0.0f ? hole->skirtMargin : margin;
            if (std::abs(offset.dotProduct(hole->axisU)) <= hole->halfU + grow && std::abs(offset.dotProduct(hole->axisV)) <= hole->halfV + grow)
            {
                return true;
            }
        }
        return false;
    }

    bool PlanetTerraComponent::lodQuadInHoles(const std::vector<const SurfaceHole*>& holes, const Ogre::Vector3& d0, const Ogre::Vector3& d1, const Ogre::Vector3& d2, const Ogre::Vector3& d3) const
    {
        const Ogre::Real radius = std::max(1.0f, true == this->lodRunning ? this->lodRadius : (nullptr != this->planet ? this->planet->getRadius() : this->radius->getReal()));
        auto inside = [radius](const SurfaceHole* hole, const Ogre::Vector3& dir) -> bool
        {
            if (dir.dotProduct(hole->centreDir) <= 0.0f)
            {
                return false;
            }
            const Ogre::Vector3 offset = (dir - hole->centreDir) * radius;
            return std::abs(offset.dotProduct(hole->axisU)) <= hole->halfU && std::abs(offset.dotProduct(hole->axisV)) <= hole->halfV;
        };

        // Normal holes: the quad centre decides
        const Ogre::Vector3 centre = (d0 + d1 + d2 + d3).normalisedCopy();
        bool anyKeep = false;
        for (const SurfaceHole* hole : holes)
        {
            if (true == hole->keepBorderQuads)
            {
                anyKeep = true;
            }
            else if (true == inside(hole, centre))
            {
                return true;
            }
        }
        if (false == anyKeep)
        {
            return false;
        }

        // keepBorderQuads holes: every corner must lie in one of them (neighbouring rectangles together count as one area)
        const Ogre::Vector3* corners[4] = {&d0, &d1, &d2, &d3};
        for (int c = 0; c < 4; ++c)
        {
            bool cornerInside = false;
            for (const SurfaceHole* hole : holes)
            {
                if (true == hole->keepBorderQuads && true == inside(hole, *corners[c]))
                {
                    cornerInside = true;
                    break;
                }
            }
            if (false == cornerInside)
            {
                return false;
            }
        }
        return true;
    }

    void PlanetTerraComponent::setUndergroundCollision(unsigned long id, const std::vector<float>& vertices, const std::vector<int>& indices, const Ogre::Vector3& centreLocal, Ogre::Real boundingRadius, bool immediate)
    {
        // The new body exists before the old one goes (immediate), else the replaced mesh gets a new body the next time the collision is updated
        OgreNewt::Body* newBody = nullptr;
        if (true == immediate && nullptr != this->lodBaseBody && false == vertices.empty() && false == indices.empty())
        {
            newBody = this->lodCreateStaticBody(vertices, indices, false);
        }
        this->removeUndergroundCollision(id);
        if (true == vertices.empty() || true == indices.empty())
        {
            return;
        }
        UndergroundCollision& entry = this->undergroundCollisions[id];
        entry.vertices = vertices;
        entry.indices = indices;
        entry.centre = centreLocal;
        entry.radius = std::max(0.0f, boundingRadius);
        entry.body = newBody;
    }

    void PlanetTerraComponent::setUndergroundCarver(unsigned long id, const UndergroundCarver& carver, const Ogre::Vector3& centreLocal, Ogre::Real boundingRadius)
    {
        if (!carver)
        {
            this->removeUndergroundCarver(id);
            return;
        }
        UndergroundCarverEntry& entry = this->undergroundCarvers[id];
        entry.carver = carver;
        entry.centre = centreLocal;
        entry.radius = std::max(0.0f, boundingRadius);
    }

    void PlanetTerraComponent::removeUndergroundCarver(unsigned long id)
    {
        this->undergroundCarvers.erase(id);
    }

    Ogre::Real PlanetTerraComponent::getUndergroundCarveDistance(const Ogre::Vector3& localPos) const
    {
        Ogre::Real distance = std::numeric_limits<Ogre::Real>::max();
        for (const auto& entry : this->undergroundCarvers)
        {
            const UndergroundCarverEntry& carver = entry.second;
            if (localPos.distance(carver.centre) > carver.radius)
            {
                continue;
            }
            distance = std::min(distance, carver.carver(localPos));
        }
        return distance;
    }

    void PlanetTerraComponent::removeUndergroundCollision(unsigned long id)
    {
        auto found = this->undergroundCollisions.find(id);
        if (found == this->undergroundCollisions.end())
        {
            return;
        }
        if (nullptr != found->second.body)
        {
            std::vector<OgreNewt::Body*> bodies{found->second.body};
            found->second.body = nullptr;
            this->lodDestroyBodies(bodies);
        }
        this->undergroundCollisions.erase(found);
    }

    void PlanetTerraComponent::lodUpdateUndergroundBodies(const Ogre::Vector3& cameraLocal, Ogre::Real distance)
    {
        // Same hysteresis as the tiles: created within the collision distance, destroyed beyond 1.5x. One Newton build per frame.
        bool built = false;
        std::vector<OgreNewt::Body*> remove;
        for (auto& entry : this->undergroundCollisions)
        {
            UndergroundCollision& underground = entry.second;
            const Ogre::Real cameraDistance = std::max(0.0f, cameraLocal.distance(underground.centre) - underground.radius);
            if (nullptr != underground.body && cameraDistance > distance * 1.5f)
            {
                remove.push_back(underground.body);
                underground.body = nullptr;
            }
            else if (nullptr == underground.body && cameraDistance <= distance && false == built)
            {
                underground.body = this->lodCreateStaticBody(underground.vertices, underground.indices, false);
                built = true;
            }
        }
        this->lodDestroyBodies(remove);
    }

    void PlanetTerraComponent::setLodTextureDetailDistance(Ogre::Real distance)
    {
        this->lodTextureDetailDistance->setValue(Ogre::Math::Clamp(distance, 1.0f, 100000.0f));
        if (true == this->lodRunning)
        {
            this->lodInvalidateAll();
        }
    }

    Ogre::Real PlanetTerraComponent::getLodTextureDetailDistance(void) const
    {
        return this->lodTextureDetailDistance->getReal();
    }

    void PlanetTerraComponent::setLodCollisionDistance(Ogre::Real distance)
    {
        this->lodCollisionDistance->setValue(Ogre::Math::Clamp(distance, 0.0f, 2000.0f));
    }

    Ogre::Real PlanetTerraComponent::getLodCollisionDistance(void) const
    {
        return this->lodCollisionDistance->getReal();
    }

    // =========================================================================
    //  Lua API
    // =========================================================================

    PlanetTerraComponent* getPlanetTerraComponent(GameObject* go)
    {
        return NOWA::makeStrongPtr(go->getComponent<PlanetTerraComponent>()).get();
    }

    PlanetTerraComponent* getPlanetTerraComponentFromName(GameObject* go, const Ogre::String& name)
    {
        return NOWA::makeStrongPtr(go->getComponentFromName<PlanetTerraComponent>(name)).get();
    }

    void PlanetTerraComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        luabind::module(lua)[luabind::class_<PlanetTerraComponent, GameObjectComponent>("PlanetTerraComponent")
                .def("setActivated", &PlanetTerraComponent::setActivated)
                .def("isActivated", &PlanetTerraComponent::isActivated)
                .def("setRadius", &PlanetTerraComponent::setRadius)
                .def("getRadius", &PlanetTerraComponent::getRadius)
                .def("setSegmentsH", &PlanetTerraComponent::setSegmentsH)
                .def("getSegmentsH", &PlanetTerraComponent::getSegmentsH)
                .def("setSegmentsV", &PlanetTerraComponent::setSegmentsV)
                .def("getSegmentsV", &PlanetTerraComponent::getSegmentsV)
                .def("setEditMode", &PlanetTerraComponent::setEditMode)
                .def("getEditMode", &PlanetTerraComponent::getEditMode)
                .def("setBrushMode", &PlanetTerraComponent::setBrushMode)
                .def("getBrushMode", &PlanetTerraComponent::getBrushMode)
                .def("setPaintLayer", &PlanetTerraComponent::setPaintLayer)
                .def("getPaintLayer", &PlanetTerraComponent::getPaintLayer)
                .def("setBrushName", &PlanetTerraComponent::setBrushName)
                .def("getBrushName", &PlanetTerraComponent::getBrushName)
                .def("setBrushSize", &PlanetTerraComponent::setBrushSize)
                .def("getBrushSize", &PlanetTerraComponent::getBrushSize)
                .def("setBrushIntensity", &PlanetTerraComponent::setBrushIntensity)
                .def("getBrushIntensity", &PlanetTerraComponent::getBrushIntensity)
                .def("setBrushFalloff", &PlanetTerraComponent::setBrushFalloff)
                .def("getBrushFalloff", &PlanetTerraComponent::getBrushFalloff)
                .def("bakeMeshToFile", &PlanetTerraComponent::bakeMeshToFile)];

        LuaScriptApi::getInstance()->addClassToCollection("PlanetTerraComponent", "class inherits GameObjectComponent", getStaticInfoText());

        LuaScriptApi::getInstance()->addClassToCollection("PlanetTerraComponent", "void setActivated(bool activated)", "Enables or disables the sculpt/paint edit mode.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetTerraComponent", "bool isActivated()", "Returns true if the edit mode is currently active.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetTerraComponent", "void setRadius(float radius)", "Sets the planet radius in world units and fully recreates the mesh. Existing sculpt data is discarded.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetTerraComponent", "float getRadius()", "Returns the current planet radius in world units.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetTerraComponent", "void setSegmentsH(uint segs)", "Sets the horizontal (longitude) tessellation and recreates the mesh. Minimum 4.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetTerraComponent", "uint getSegmentsH()", "Returns the current horizontal tessellation segment count.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetTerraComponent", "void setSegmentsV(uint segs)", "Sets the vertical (latitude) tessellation and recreates the mesh. Minimum 4.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetTerraComponent", "uint getSegmentsV()", "Returns the current vertical tessellation segment count.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetTerraComponent", "void setEditMode(string mode)", "Sets the active edit mode. Valid values: 'Sculpt', 'Paint'.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetTerraComponent", "string getEditMode()", "Returns the active edit mode: 'Sculpt' or 'Paint'.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetTerraComponent", "void setBrushMode(string mode)", "Sets the sculpt brush mode. Valid values: 'Pull', 'Push', 'Smooth', 'Flatten', 'Inflate'.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetTerraComponent", "string getBrushMode()", "Returns the current sculpt brush mode.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetTerraComponent", "void setPaintLayer(string layer)", "Sets the active paint layer. Valid values: '0', '1', '2', '3' (maps to RGBA channels of the blend texture).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetTerraComponent", "string getPaintLayer()", "Returns the active paint layer as a string '0'..'3'.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetTerraComponent", "void setBrushName(string name)", "Loads the named brush image from the Brushes resource group as the active brush mask.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetTerraComponent", "string getBrushName()", "Returns the filename of the currently active brush image.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetTerraComponent", "void setBrushSize(float size)", "Sets the brush radius. In Sculpt mode: world units. In Paint mode: blend-texture pixels.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetTerraComponent", "float getBrushSize()", "Returns the current brush radius.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetTerraComponent", "void setBrushIntensity(float intensity)", "Sets the brush strength per application step. Range 0..1.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetTerraComponent", "float getBrushIntensity()", "Returns the current brush intensity.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetTerraComponent", "void setBrushFalloff(float falloff)", "Sets the brush edge falloff exponent. Higher values produce a sharper edge.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetTerraComponent", "float getBrushFalloff()", "Returns the current brush falloff exponent.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetTerraComponent", "bool bakeMeshToFile()", "Exports the current planet mesh to '<goName>_Planet.mesh' in the scene folder. Returns true on success.");

        gameObjectClass.def("getPlanetTerraComponent", (PlanetTerraComponent * (*)(GameObject*)) & getPlanetTerraComponent);
        gameObjectClass.def("getPlanetTerraComponentFromName", &getPlanetTerraComponentFromName);
        gameObjectControllerClass.def("castPlanetTerraComponent", &GameObjectController::cast<PlanetTerraComponent>);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "PlanetTerraComponent getPlanetTerraComponent()", "Gets the PlanetTerraComponent from this GameObject.");
    }

    // =========================================================================
    //  Shore map for the PlanetOceanComponent (surf, foam, shallow tint)
    // =========================================================================

    namespace
    {
        constexpr int SHORE_TILE_TEXELS = 32;              // texels per shore tile edge
        constexpr int SHORE_CLASSIFY_SAMPLES = 5;          // coarse height samples per tile edge for the classification
        constexpr double SHORE_FRAME_BUDGET_MS = 1.5;      // logic-thread time per planet and frame (classification + baking)
        constexpr Ogre::Real SHORE_MAX_ALTITUDE = 4000.0f; // no baking while the camera is higher above the sea
        constexpr Ogre::Real SHORE_LAND_LIMIT = 3.0f;      // terrain higher above the sea than this needs no shore data
        constexpr Ogre::Real SHORE_HEIGHT_CLAMP = 1000.0f;

        struct ShoreMapSettings
        {
            bool enabled = false;
            int texelsPerFace = 0;
            Ogre::Real seaRadius = 0.0f;
            Ogre::Real maxDepth = 4.0f;
        };

        // Reads the PlanetOceanComponent on the same game object by its attributes (no plugin link)
        ShoreMapSettings lodGetShoreMapSettings(GameObject* gameObject)
        {
            ShoreMapSettings settings;
            if (nullptr == gameObject)
            {
                return settings;
            }

            for (auto& component : *gameObject->getComponents())
            {
                GameObjectCompPtr componentPtr = std::get<COMPONENT>(component);
                if (nullptr == componentPtr || "PlanetOceanComponent" != componentPtr->getClassName())
                {
                    continue;
                }

                Variant* activatedAttribute = componentPtr->getAttribute("Activated");
                Variant* radiusAttribute = componentPtr->getAttribute("Radius");
                Variant* resolutionAttribute = componentPtr->getAttribute("Shore Map Resolution");
                Variant* maxDepthAttribute = componentPtr->getAttribute("Shore Max Depth");
                if (nullptr == radiusAttribute || nullptr == resolutionAttribute || nullptr == maxDepthAttribute)
                {
                    continue;
                }
                if (nullptr != activatedAttribute && false == activatedAttribute->getBool())
                {
                    continue;
                }

                const unsigned int resolution = resolutionAttribute->getUInt();
                if (0u == resolution)
                {
                    continue;
                }

                // Multiple of the tile size, 64 .. 4096 texels per cube face edge (atlas 3N x 2N half floats)
                int texels = static_cast<int>(std::min(resolution, 4096u));
                texels = ((texels + SHORE_TILE_TEXELS - 1) / SHORE_TILE_TEXELS) * SHORE_TILE_TEXELS;
                texels = std::max(64, texels);

                settings.enabled = true;
                settings.texelsPerFace = texels;
                settings.seaRadius = radiusAttribute->getReal();
                settings.maxDepth = std::max(0.1f, maxDepthAttribute->getReal());
                return settings;
            }
            return settings;
        }
    }

    void PlanetTerraComponent::shoreReset(bool clearOcean)
    {
        const bool wasActive = this->shoreActive;

        this->shoreActive = false;
        this->shoreRecreate = false;
        this->shoreTexelsPerFace = 0;
        this->shoreSeaRadius = 0.0f;
        this->shoreMaxDepth = 0.0f;
        this->shoreHeightVersion = 0u;
        this->shoreClassifyNext = 0u;
        this->shoreCandidates.clear();
        this->shoreCandidatesDirty = false;
        this->shoreSortCamera = Ogre::Vector3(std::numeric_limits<Ogre::Real>::max());
        this->shoreTiles.clear();
        this->shoreTilesSent = 0u;
        this->shoreResyncTimer = 0.0f;

        if (true == clearOcean && true == wasActive && nullptr != this->gameObjectPtr)
        {
            Ogre::SceneNode* node = this->gameObjectPtr->getSceneNode();
            NOWA::GraphicsModule::RenderCommand renderCommand = [node]()
            {
                PlanetOcean* ocean = PlanetOcean::getForSceneNode(node);
                if (nullptr != ocean)
                {
                    ocean->clearShoreMap();
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "PlanetTerraComponent::shoreReset");
        }
    }

    void PlanetTerraComponent::shoreClassifyTiles(double budgetMs, const std::chrono::steady_clock::time_point& start)
    {
        // A tile needs shore data if its terrain can come near the sea level: between the end of the shallow water
        // (Shore Max Depth) and a few metres above the sea. The coarse height (planet shape) is sampled 5 x 5 times per tile;
        // the margin covers the fine detail noise and the coarse shape between the samples.
        const int tilesPerEdge = this->shoreTexelsPerFace / SHORE_TILE_TEXELS;
        const size_t tileCount = 6u * static_cast<size_t>(tilesPerEdge) * static_cast<size_t>(tilesPerEdge);
        const Ogre::Real detailMargin = 2.0f * this->lodFineMargin() + 4.0f;
        const Ogre::Real lowerLimit = -(this->shoreMaxDepth + 1.0f);
        const Ogre::Real tileStep = 2.0f / static_cast<Ogre::Real>(tilesPerEdge);

        size_t processed = 0u;
        while (this->shoreClassifyNext < tileCount)
        {
            const size_t index = this->shoreClassifyNext++;
            const int face = static_cast<int>(index / (static_cast<size_t>(tilesPerEdge) * static_cast<size_t>(tilesPerEdge)));
            const int rest = static_cast<int>(index % (static_cast<size_t>(tilesPerEdge) * static_cast<size_t>(tilesPerEdge)));
            const int tileY = rest / tilesPerEdge;
            const int tileX = rest % tilesPerEdge;

            const Ogre::Real s0 = -1.0f + static_cast<Ogre::Real>(tileX) * tileStep;
            const Ogre::Real t0 = -1.0f + static_cast<Ogre::Real>(tileY) * tileStep;

            Ogre::Real minHeight = std::numeric_limits<Ogre::Real>::max();
            Ogre::Real maxHeight = -std::numeric_limits<Ogre::Real>::max();
            for (int j = 0; j < SHORE_CLASSIFY_SAMPLES; ++j)
            {
                const Ogre::Real t = t0 + tileStep * static_cast<Ogre::Real>(j) / static_cast<Ogre::Real>(SHORE_CLASSIFY_SAMPLES - 1);
                for (int i = 0; i < SHORE_CLASSIFY_SAMPLES; ++i)
                {
                    const Ogre::Real s = s0 + tileStep * static_cast<Ogre::Real>(i) / static_cast<Ogre::Real>(SHORE_CLASSIFY_SAMPLES - 1);
                    const Ogre::Real height = this->lodRadius + this->lodCoarseHeight(lodFaceToDirection(face, s, t)) - this->shoreSeaRadius;
                    minHeight = std::min(minHeight, height);
                    maxHeight = std::max(maxHeight, height);
                }
            }

            const Ogre::Real margin = detailMargin + 0.25f * (maxHeight - minHeight);
            if (maxHeight + margin >= lowerLimit && minHeight - margin <= SHORE_LAND_LIMIT)
            {
                ShoreTileCandidate candidate;
                candidate.face = face;
                candidate.x = tileX;
                candidate.y = tileY;
                candidate.center = lodFaceToDirection(face, s0 + 0.5f * tileStep, t0 + 0.5f * tileStep);
                this->shoreCandidates.push_back(candidate);
                this->shoreCandidatesDirty = true;
            }

            if (0u == (++processed & 63u) && lodElapsedMs(start) >= budgetMs)
            {
                break;
            }
        }
    }

    PlanetOcean::ShoreTilePtr PlanetTerraComponent::shoreBakeTile(const ShoreTileCandidate& candidate) const
    {
        // Terrain height above the sea level per texel centre, the same surface as the LOD chunks (coarse shape + detail noise)
        std::shared_ptr<PlanetOcean::ShoreTile> tile = std::make_shared<PlanetOcean::ShoreTile>();
        tile->face = candidate.face;
        tile->x0 = candidate.x * SHORE_TILE_TEXELS;
        tile->y0 = candidate.y * SHORE_TILE_TEXELS;
        tile->size = SHORE_TILE_TEXELS;
        tile->heights.resize(static_cast<size_t>(SHORE_TILE_TEXELS) * static_cast<size_t>(SHORE_TILE_TEXELS));

        const Ogre::Real texelStep = 2.0f / static_cast<Ogre::Real>(this->shoreTexelsPerFace);
        for (int y = 0; y < SHORE_TILE_TEXELS; ++y)
        {
            const Ogre::Real t = -1.0f + (static_cast<Ogre::Real>(tile->y0 + y) + 0.5f) * texelStep;
            for (int x = 0; x < SHORE_TILE_TEXELS; ++x)
            {
                const Ogre::Real s = -1.0f + (static_cast<Ogre::Real>(tile->x0 + x) + 0.5f) * texelStep;
                Ogre::Real height = this->lodRadius + this->getLodSurfaceHeight(lodFaceToDirection(candidate.face, s, t)) - this->shoreSeaRadius;
                height = std::max(-SHORE_HEIGHT_CLAMP, std::min(SHORE_HEIGHT_CLAMP, height));
                tile->heights[static_cast<size_t>(y) * static_cast<size_t>(SHORE_TILE_TEXELS) + static_cast<size_t>(x)] = Ogre::Bitwise::floatToHalf(height);
            }
        }
        return tile;
    }

    void PlanetTerraComponent::shoreUpdate(const Ogre::Vector3& cameraLocal, Ogre::Real dt)
    {
        const ShoreMapSettings settings = lodGetShoreMapSettings(this->gameObjectPtr.get());
        if (false == settings.enabled)
        {
            if (true == this->shoreActive)
            {
                this->shoreReset(true);
            }
            return;
        }

        const Ogre::Real cameraAltitude = cameraLocal.length() - settings.seaRadius;

        // Far away (other planet, orbit): free the shore map, it is baked again on the next approach
        if (cameraAltitude > 2.0f * SHORE_MAX_ALTITUDE)
        {
            if (true == this->shoreActive)
            {
                this->shoreReset(true);
            }
            return;
        }

        // (Re)start on new settings or a changed planet surface
        if (false == this->shoreActive || settings.texelsPerFace != this->shoreTexelsPerFace || settings.seaRadius != this->shoreSeaRadius || settings.maxDepth != this->shoreMaxDepth || this->lodHeightVersion != this->shoreHeightVersion)
        {
            this->shoreReset(false);
            this->shoreActive = true;
            this->shoreRecreate = true;
            this->shoreTexelsPerFace = settings.texelsPerFace;
            this->shoreSeaRadius = settings.seaRadius;
            this->shoreMaxDepth = settings.maxDepth;
            this->shoreHeightVersion = this->lodHeightVersion;
        }

        const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();

        if (cameraAltitude <= SHORE_MAX_ALTITUDE)
        {
            // 1) Find the coastal tiles (whole planet, spread over a few frames)
            this->shoreClassifyTiles(SHORE_FRAME_BUDGET_MS * 0.5, start);

            // 2) Nearest tiles first (sorted again when the camera travelled a bit)
            Ogre::Vector3 cameraDir = cameraLocal;
            if (cameraDir.squaredLength() > 1e-6f)
            {
                cameraDir.normalise();
            }
            else
            {
                cameraDir = Ogre::Vector3::UNIT_Y;
            }
            if (true == this->shoreCandidatesDirty || cameraLocal.distance(this->shoreSortCamera) > 300.0f)
            {
                this->shoreCandidatesDirty = false;
                this->shoreSortCamera = cameraLocal;
                std::sort(this->shoreCandidates.begin(), this->shoreCandidates.end(),
                    [&cameraDir](const ShoreTileCandidate& a, const ShoreTileCandidate& b)
                    {
                        return a.center.dotProduct(cameraDir) < b.center.dotProduct(cameraDir);
                    });
            }

            // 3) Bake within the time budget (at least one tile per frame)
            bool bakedOne = false;
            while (false == this->shoreCandidates.empty() && (false == bakedOne || lodElapsedMs(start) < SHORE_FRAME_BUDGET_MS))
            {
                const ShoreTileCandidate candidate = this->shoreCandidates.back();
                this->shoreCandidates.pop_back();
                this->shoreTiles.push_back(this->shoreBakeTile(candidate));
                bakedOne = true;
            }
        }

        // 4) Hand new tiles to the ocean. Every 2 s also without new tiles: a recreated ocean (other radius, datablock, ...)
        //    has no shore map yet and then builds it from all tiles.
        this->shoreResyncTimer += dt;
        const bool resync = this->shoreResyncTimer >= 2.0f;
        if (false == this->shoreRecreate && false == resync && this->shoreTilesSent == this->shoreTiles.size())
        {
            return;
        }
        if (true == resync)
        {
            this->shoreResyncTimer = 0.0f;
        }

        Ogre::SceneNode* node = this->gameObjectPtr->getSceneNode();
        std::vector<PlanetOcean::ShoreTilePtr> tiles = this->shoreTiles;
        const size_t firstNewTile = this->shoreTilesSent;
        const bool recreate = this->shoreRecreate;
        const int texelsPerFace = this->shoreTexelsPerFace;
        const float deepFill = -(this->shoreMaxDepth + 1.0f);

        this->shoreTilesSent = this->shoreTiles.size();
        this->shoreRecreate = false;

        NOWA::GraphicsModule::RenderCommand renderCommand = [node, tiles = std::move(tiles), firstNewTile, recreate, texelsPerFace, deepFill]()
        {
            PlanetOcean* ocean = PlanetOcean::getForSceneNode(node);
            if (nullptr != ocean)
            {
                ocean->updateShoreMap(texelsPerFace, deepFill, tiles, firstNewTile, recreate);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "PlanetTerraComponent::shoreUpdate");
    }

} // namespace NOWA