#include "NOWAPrecompiled.h"
#include "PlanetDigComponent.h"
#include "../../PlanetTerraComponent/code/PlanetTerraComponent.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/GameObjectFactory.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "modules/GraphicsModule.h"
#include "modules/LuaScriptApi.h"
#include "planetterra/PlanetTerra.h"
#include "utilities/Helper.h"
#include "utilities/XMLConverter.h"

#include "RenderQueueEnums.h"

#include "OgreAbiUtils.h"
#include "OgreHlmsManager.h"
#include "OgreHlmsPbsDatablock.h"
#include "OgreMeshManager2.h"
#include "OgreSubMesh2.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>

namespace
{
    // Cells per column edge (horizontal)
    const int CELLS = 16;
    // Digs within this distance of a site origin use its grid
    const Ogre::Real SITE_RADIUS = 150.0f;
    // Ids of the surface holes and underground collisions of PlanetTerra
    const unsigned long DIG_ID_BASE = 0xD1600000ul;
    // The untouched voxel surface lies this far below the terrain, so the terrain wins where both overlap
    const Ogre::Real SURFACE_OFFSET = 0.05f;
    // Caves are kept a little bigger in the voxels, so their walls stay hidden behind the cave mesh
    const Ogre::Real CAVE_INFLATE = 0.3f;
    const Ogre::Real MAX_SPHERE_RADIUS = 20.0f;
    // Saved digging: at most this many operations, written this long after the last change, replayed this many per frame
    const size_t MAX_OPERATIONS = 50000u;
    const Ogre::Real SAVE_DELAY = 2.0f;
    const size_t REPLAY_PER_FRAME = 8u;
    // "NDIG" and the layout version of the .dig file
    const uint32_t DIG_FILE_MAGIC = 0x4749444Eu;
    const uint32_t DIG_FILE_VERSION = 1u;
    // Columns reach this far beyond the dug ground: the terrain quads that the hole keeps at its border (up to one LOD quad) never cover dug ground
    const Ogre::Real HOLE_GUARD = 2.5f;
    // The chunk skirts are left out this far around a column footprint (they would hang into the dug ground)
    const Ogre::Real HOLE_SKIRT_MARGIN = 3.0f;
    // Neighbouring footprints overlap this much, so no terrain quad survives on their shared border
    const Ogre::Real HOLE_OVERLAP = 0.1f;
    // Air above the highest terrain point of a column (room for filled ground)
    const Ogre::Real TOP_MARGIN = 6.0f;
    // Terrain height is sampled every this many voxel layers and interpolated in between
    const int HEIGHT_ANCHOR = 8;

    // A sample exactly on the surface (0) would pull the vertices of all cells around it onto the sample: kept a little in the air
    inline float awayFromZero(Ogre::Real density, Ogre::Real voxel)
    {
        const Ogre::Real epsilon = voxel * 0.001f;
        return static_cast<float>(density >= 0.0f && density < epsilon ? epsilon : density);
    }
}

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    PlanetDigComponent::PlanetDigComponent() :
        GameObjectComponent(),
        name("PlanetDigComponent"),
        activated(new Variant(PlanetDigComponent::AttrActivated(), true, this->attributes)),
        voxelSize(new Variant(PlanetDigComponent::AttrVoxelSize(), 0.5f, this->attributes)),
        maxDigDepth(new Variant(PlanetDigComponent::AttrMaxDigDepth(), 16.0f, this->attributes)),
        maxColumns(new Variant(PlanetDigComponent::AttrMaxColumns(), static_cast<unsigned int>(128), this->attributes)),
        rebuildsPerFrame(new Variant(PlanetDigComponent::AttrRebuildsPerFrame(), static_cast<unsigned int>(2), this->attributes)),
        usePlanetMaterial(new Variant(PlanetDigComponent::AttrUsePlanetMaterial(), true, this->attributes)),
        datablock(new Variant(PlanetDigComponent::AttrDatablock(), Ogre::String("CanyonRock"), this->attributes)),
        textureScale(new Variant(PlanetDigComponent::AttrTextureScale(), 4.0f, this->attributes)),
        castShadows(new Variant(PlanetDigComponent::AttrCastShadows(), false, this->attributes)),
        saveDigging(new Variant(PlanetDigComponent::AttrSaveDigging(), true, this->attributes)),
        rootNode(nullptr),
        nextColumnId(0ul),
        meshCounter(0u)
    {
        this->activated->setDescription("Allows digging and filling (only while simulating).");
        this->voxelSize->setDescription("Edge length of one voxel in metres. Smaller = finer holes, more triangles. A column is 16 voxels wide. "
                                        "Changing it removes everything dug so far.");
        this->voxelSize->setConstraints(0.1f, 4.0f);
        this->maxDigDepth->setDescription("How deep below the terrain digging is possible in metres (the bottom of the columns stays solid).");
        this->maxDigDepth->setConstraints(1.0f, 200.0f);
        this->maxColumns->setDescription("Upper bound of voxel columns (memory: about 70 KB each at 16 m depth). Digging outside of the existing columns stops there.");
        this->maxColumns->setConstraints(1u, 4096u);
        this->rebuildsPerFrame->setDescription("At most this many changed columns get a new mesh and collision per frame.");
        this->rebuildsPerFrame->setConstraints(1u, 16u);
        this->usePlanetMaterial->setDescription("The dug ground uses the material and texture coordinates of the planet terrain, so it looks like the ground around it. "
                                                "Off: 'Datablock' with box mapping.");
        this->datablock->setDescription("PBS datablock of the dug ground if 'Use Planet Material' is off, e.g. CanyonRock. The texture is projected along the dominant axis (box mapping).");
        this->textureScale->setDescription("Metres of one texture repetition.");
        this->textureScale->setConstraints(0.25f, 100.0f);
        this->castShadows->setDescription("Whether the dug ground casts shadows.");
        this->saveDigging->setDescription("Remembers every dig and fill and saves it next to the scene (<game object>_PlanetDig_<id>.dig, a few bytes per operation). "
                                          "When the simulation starts again, the dug ground comes back. Lua reset() deletes it.");
    }

    PlanetDigComponent::~PlanetDigComponent()
    {
        // Destruction in onRemoveComponent
    }

    void PlanetDigComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<PlanetDigComponent>(PlanetDigComponent::getStaticClassId(), PlanetDigComponent::getStaticClassName());
    }

    void PlanetDigComponent::initialise()
    {
        // Called too early
    }

    void PlanetDigComponent::shutdown()
    {
        // Called too late
    }

    void PlanetDigComponent::uninstall()
    {
        // Called too late
    }

    const Ogre::String& PlanetDigComponent::getName() const
    {
        return this->name;
    }

    void PlanetDigComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool PlanetDigComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetDigComponent::AttrActivated())
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetDigComponent::AttrVoxelSize())
        {
            this->voxelSize->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetDigComponent::AttrMaxDigDepth())
        {
            this->maxDigDepth->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetDigComponent::AttrMaxColumns())
        {
            this->maxColumns->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetDigComponent::AttrRebuildsPerFrame())
        {
            this->rebuildsPerFrame->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetDigComponent::AttrUsePlanetMaterial())
        {
            this->usePlanetMaterial->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetDigComponent::AttrDatablock())
        {
            this->datablock->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetDigComponent::AttrTextureScale())
        {
            this->textureScale->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetDigComponent::AttrCastShadows())
        {
            this->castShadows->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == PlanetDigComponent::AttrSaveDigging())
        {
            this->saveDigging->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        return true;
    }

    bool PlanetDigComponent::postInit(void)
    {
        GameObjectComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlanetDigComponent] Init component for game object: " + this->gameObjectPtr->getName());
        return true;
    }

    bool PlanetDigComponent::connect(void)
    {
        GameObjectComponent::connect();
        return true;
    }

    bool PlanetDigComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();

        // The dug ground exists only while simulating; what was dug is written first and comes back with the next start
        if (true == this->operationsDirty)
        {
            this->saveOperations();
        }
        this->clearColumns();
        this->operations.clear();
        this->appliedOperations = 0u;
        this->operationsLoaded = false;
        this->destroyRootNode();
        return true;
    }

    bool PlanetDigComponent::onCloned(void)
    {
        return true;
    }

    void PlanetDigComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        if (true == this->operationsDirty)
        {
            this->saveOperations();
        }
        this->clearColumns();
        this->operations.clear();
        this->appliedOperations = 0u;
        this->destroyRootNode();
    }

    GameObjectCompPtr PlanetDigComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        // A planet is not cloned
        return GameObjectCompPtr();
    }

    PlanetTerraComponent* PlanetDigComponent::findPlanetTerraComponent(void) const
    {
        return NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PlanetTerraComponent>()).get();
    }

    // =========================================================================
    //  Sites and columns
    // =========================================================================

    uint64_t PlanetDigComponent::columnKey(unsigned int site, int columnX, int columnY) const
    {
        const uint64_t x = static_cast<uint64_t>(static_cast<int64_t>(columnX) + 0x8000000LL) & 0xFFFFFFFULL;
        const uint64_t y = static_cast<uint64_t>(static_cast<int64_t>(columnY) + 0x8000000LL) & 0xFFFFFFFULL;
        return (static_cast<uint64_t>(site & 0xFFu) << 56) | (x << 28) | y;
    }

    Ogre::Vector3 PlanetDigComponent::samplePosition(const Column& column, int s, int t, int u) const
    {
        const Site& site = this->sites[column.site];
        const Ogre::Real x = static_cast<Ogre::Real>(column.cellX + s - 1) * site.voxelSize;
        const Ogre::Real y = static_cast<Ogre::Real>(column.cellY + t - 1) * site.voxelSize;
        const Ogre::Real z = static_cast<Ogre::Real>(column.baseZ + u - 1) * site.voxelSize;
        return site.origin + site.axisX * x + site.axisY * y + site.up * z;
    }

    size_t PlanetDigComponent::sampleIndex(const Column& column, int s, int t, int u) const
    {
        const size_t p = static_cast<size_t>(CELLS + 3);
        return (static_cast<size_t>(u) * p + static_cast<size_t>(t)) * p + static_cast<size_t>(s);
    }

    unsigned int PlanetDigComponent::findOrCreateSite(PlanetTerraComponent* planetTerraComponent, const Ogre::Vector3& localPosition)
    {
        for (unsigned int i = 0; i < static_cast<unsigned int>(this->sites.size()); ++i)
        {
            if (this->sites[i].origin.distance(localPosition) < SITE_RADIUS)
            {
                return i;
            }
        }

        const Ogre::Real radius = planetTerraComponent->getPlanetTerra()->getRadius();
        Site site;
        site.up = localPosition.normalisedCopy();
        site.origin = site.up * (radius + planetTerraComponent->getLodSurfaceHeight(site.up));
        site.axisX = site.up.perpendicular().normalisedCopy();
        site.axisY = site.up.crossProduct(site.axisX).normalisedCopy();
        site.voxelSize = Ogre::Math::Clamp(this->voxelSize->getReal(), 0.1f, 4.0f);
        this->sites.push_back(site);
        return static_cast<unsigned int>(this->sites.size() - 1u);
    }

    PlanetDigComponent::Column* PlanetDigComponent::createColumn(PlanetTerraComponent* planetTerraComponent, unsigned int siteIndex, int columnX, int columnY)
    {
        const Site& site = this->sites[siteIndex];
        const Ogre::Real radius = planetTerraComponent->getPlanetTerra()->getRadius();
        const Ogre::Real voxel = site.voxelSize;
        const Ogre::Real columnSize = static_cast<Ogre::Real>(CELLS) * voxel;

        Column column;
        column.id = DIG_ID_BASE + (this->nextColumnId++ & 0xFFFFul);
        column.site = siteIndex;
        column.cellX = columnX * CELLS;
        column.cellY = columnY * CELLS;

        // Height range of the terrain over the footprint and its padding (on the site's up axis)
        Ogre::Real minZ = std::numeric_limits<Ogre::Real>::max();
        Ogre::Real maxZ = -std::numeric_limits<Ogre::Real>::max();
        const Ogre::Real rangeStart = -2.0f * voxel;
        const Ogre::Real rangeStep = (columnSize + 4.0f * voxel) / 8.0f;
        for (int a = 0; a <= 8; ++a)
        {
            for (int b = 0; b <= 8; ++b)
            {
                const Ogre::Vector3 point = site.origin + site.axisX * (static_cast<Ogre::Real>(columnX) * columnSize + rangeStart + rangeStep * static_cast<Ogre::Real>(a)) +
                                            site.axisY * (static_cast<Ogre::Real>(columnY) * columnSize + rangeStart + rangeStep * static_cast<Ogre::Real>(b));
                const Ogre::Vector3 dir = point.normalisedCopy();
                const Ogre::Vector3 surface = dir * (radius + planetTerraComponent->getLodSurfaceHeight(dir));
                const Ogre::Real z = (surface - site.origin).dotProduct(site.up);
                minZ = std::min(minZ, z);
                maxZ = std::max(maxZ, z);
            }
        }
        const Ogre::Real digDepth = std::max(1.0f, this->maxDigDepth->getReal());
        // On the global voxel grid of the site, so neighbouring columns share their sample positions exactly
        column.baseZ = static_cast<int>(std::floor((minZ - digDepth - 2.0f) / voxel));
        const int topZ = static_cast<int>(std::ceil((maxZ + TOP_MARGIN) / voxel));
        column.cellsZ = std::max(4, topZ - column.baseZ);

        const int p = CELLS + 3;
        const int q = column.cellsZ + 3;
        const size_t sampleCount = static_cast<size_t>(p) * static_cast<size_t>(p) * static_cast<size_t>(q);
        column.density.assign(sampleCount, 0.0f);
        column.locked.assign(sampleCount, false);

        // The terrain height changes a little along a sample line (its direction from the planet centre changes with z). It is taken at
        // anchor layers every HEIGHT_ANCHOR voxels of the GLOBAL grid and interpolated, so every column gets exactly the same values for
        // the samples it shares with its neighbours (no cracks).
        const int firstLayer = column.baseZ - 1;
        const int lastLayer = column.baseZ + q - 2;
        const int firstAnchor = static_cast<int>(std::floor(static_cast<double>(firstLayer) / static_cast<double>(HEIGHT_ANCHOR)));
        const int lastAnchor = static_cast<int>(std::floor(static_cast<double>(lastLayer) / static_cast<double>(HEIGHT_ANCHOR))) + 1;
        std::vector<Ogre::Real> anchorHeights(static_cast<size_t>(lastAnchor - firstAnchor + 1), 0.0f);

        for (int t = 0; t < p; ++t)
        {
            for (int s = 0; s < p; ++s)
            {
                const Ogre::Vector3 lineBase = site.origin + site.axisX * (static_cast<Ogre::Real>(column.cellX + s - 1) * voxel) + site.axisY * (static_cast<Ogre::Real>(column.cellY + t - 1) * voxel);
                for (int k = firstAnchor; k <= lastAnchor; ++k)
                {
                    const Ogre::Vector3 anchor = lineBase + site.up * (static_cast<Ogre::Real>(k * HEIGHT_ANCHOR) * voxel);
                    anchorHeights[static_cast<size_t>(k - firstAnchor)] = planetTerraComponent->getLodSurfaceHeight(anchor.normalisedCopy());
                }
                for (int u = 0; u < q; ++u)
                {
                    const int layer = column.baseZ + u - 1;
                    const int k = static_cast<int>(std::floor(static_cast<double>(layer) / static_cast<double>(HEIGHT_ANCHOR)));
                    const Ogre::Real blend = static_cast<Ogre::Real>(layer - k * HEIGHT_ANCHOR) / static_cast<Ogre::Real>(HEIGHT_ANCHOR);
                    const Ogre::Real height0 = anchorHeights[static_cast<size_t>(k - firstAnchor)];
                    const Ogre::Real height1 = anchorHeights[static_cast<size_t>(k + 1 - firstAnchor)];
                    const Ogre::Real height = height0 + (height1 - height0) * blend;

                    const Ogre::Vector3 position = this->samplePosition(column, s, t, u);
                    const Ogre::Real terrain = position.length() - (radius + height);
                    Ogre::Real density = terrain + SURFACE_OFFSET;

                    const Ogre::Real carve = planetTerraComponent->getUndergroundCarveDistance(position);
                    if (carve < std::numeric_limits<Ogre::Real>::max())
                    {
                        density = std::max(density, CAVE_INFLATE - carve);
                    }
                    const size_t index = this->sampleIndex(column, s, t, u);
                    if (terrain < -digDepth)
                    {
                        // Depends only on the position: the same in every column that holds this sample
                        column.locked[index] = true;
                    }
                    if (u <= 1)
                    {
                        density = std::min(density, -voxel);
                    }
                    else if (u >= q - 2)
                    {
                        density = std::max(density, voxel);
                    }
                    column.density[index] = awayFromZero(density, voxel);
                }
            }
        }

        // Footprint centre on the terrain: origin of the render node
        const Ogre::Vector3 footprintCentre = site.origin + site.axisX * ((static_cast<Ogre::Real>(columnX) + 0.5f) * columnSize) + site.axisY * ((static_cast<Ogre::Real>(columnY) + 0.5f) * columnSize);
        const Ogre::Vector3 centreDir = footprintCentre.normalisedCopy();
        column.centre = centreDir * (radius + planetTerraComponent->getLodSurfaceHeight(centreDir));
        column.render = std::make_shared<ColumnRender>();

        auto result = this->columns.emplace(this->columnKey(siteIndex, columnX, columnY), std::move(column));
        return &result.first->second;
    }

    bool PlanetDigComponent::applySphere(const Ogre::Vector3& worldPosition, Ogre::Real radius, bool dig)
    {
        if (false == this->activated->getBool())
        {
            return false;
        }
        PlanetTerraComponent* planetTerraComponent = this->findPlanetTerraComponent();
        if (nullptr == planetTerraComponent || nullptr == planetTerraComponent->getPlanetTerra() || false == planetTerraComponent->isLodActive())
        {
            return false;
        }

        // The saved operations first, so the order stays the same as when they were made
        if (false == this->operationsLoaded)
        {
            this->loadOperations();
        }
        this->replayOperations(planetTerraComponent, 0u);

        radius = Ogre::Math::Clamp(radius, 0.1f, MAX_SPHERE_RADIUS);
        Ogre::Vector3 local = this->gameObjectPtr->getOrientation().Inverse() * (worldPosition - this->gameObjectPtr->getPosition());
        local /= this->gameObjectPtr->getScale();

        const bool changed = this->applySphereLocal(planetTerraComponent, local, radius, dig);
        if (true == changed && true == this->saveDigging->getBool())
        {
            if (this->operations.size() < MAX_OPERATIONS)
            {
                DigOperation operation;
                operation.local = local;
                operation.radius = radius;
                operation.dig = dig;
                this->operations.push_back(operation);
                this->appliedOperations = this->operations.size();
                this->operationsDirty = true;
                this->saveTimer = SAVE_DELAY;
            }
            else if (this->operations.size() == MAX_OPERATIONS)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL,
                    "[PlanetDigComponent] " + Ogre::StringConverter::toString(MAX_OPERATIONS) + " saved operations reached on '" + this->gameObjectPtr->getName() + "', further digging is not saved.");
            }
        }
        return changed;
    }

    bool PlanetDigComponent::applySphereLocal(PlanetTerraComponent* planetTerraComponent, const Ogre::Vector3& local, Ogre::Real radius, bool dig)
    {
        const unsigned int siteIndex = this->findOrCreateSite(planetTerraComponent, local);
        const Site site = this->sites[siteIndex];
        const Ogre::Real voxel = site.voxelSize;
        const Ogre::Real columnSize = static_cast<Ogre::Real>(CELLS) * voxel;
        const Ogre::Vector3 relative = local - site.origin;
        const Ogre::Real x = relative.dotProduct(site.axisX);
        const Ogre::Real y = relative.dotProduct(site.axisY);
        const Ogre::Real z = relative.dotProduct(site.up);

        // Every column whose samples (padding included) the sphere can reach
        const Ogre::Real reach = radius + voxel * 2.0f + HOLE_GUARD;
        const int columnX0 = static_cast<int>(std::floor((x - reach) / columnSize));
        const int columnX1 = static_cast<int>(std::floor((x + reach) / columnSize));
        const int columnY0 = static_cast<int>(std::floor((y - reach) / columnSize));
        const int columnY1 = static_cast<int>(std::floor((y + reach) / columnSize));

        const int p = CELLS + 3;
        bool changed = false;
        for (int columnX = columnX0; columnX <= columnX1; ++columnX)
        {
            for (int columnY = columnY0; columnY <= columnY1; ++columnY)
            {
                bool created = false;
                Column* column = nullptr;
                auto found = this->columns.find(this->columnKey(siteIndex, columnX, columnY));
                if (found != this->columns.end())
                {
                    column = &found->second;
                }
                else
                {
                    if (this->columns.size() >= static_cast<size_t>(this->maxColumns->getUInt()))
                    {
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL,
                            "[PlanetDigComponent] 'Max Columns' (" + Ogre::StringConverter::toString(this->maxColumns->getUInt()) + ") reached on '" + this->gameObjectPtr->getName() + "', no new dug ground.");
                        continue;
                    }
                    column = this->createColumn(planetTerraComponent, siteIndex, columnX, columnY);
                    created = true;
                }

                // Samples within the box around the sphere
                const int q = column->cellsZ + 3;
                const int s0 = std::max(0, static_cast<int>(std::floor((x - radius) / voxel)) - column->cellX);
                const int s1 = std::min(p - 1, static_cast<int>(std::ceil((x + radius) / voxel)) - column->cellX + 2);
                const int t0 = std::max(0, static_cast<int>(std::floor((y - radius) / voxel)) - column->cellY);
                const int t1 = std::min(p - 1, static_cast<int>(std::ceil((y + radius) / voxel)) - column->cellY + 2);
                const int u0 = std::max(0, static_cast<int>(std::floor((z - radius) / voxel)) - column->baseZ);
                const int u1 = std::min(q - 1, static_cast<int>(std::ceil((z + radius) / voxel)) - column->baseZ + 2);

                bool touched = false;
                for (int u = u0; u <= u1; ++u)
                {
                    for (int t = t0; t <= t1; ++t)
                    {
                        for (int s = s0; s <= s1; ++s)
                        {
                            const Ogre::Real sphere = this->samplePosition(*column, s, t, u).distance(local) - radius;
                            if (sphere > voxel)
                            {
                                continue;
                            }
                            const size_t index = this->sampleIndex(*column, s, t, u);
                            if (true == dig && true == column->locked[index])
                            {
                                continue;
                            }
                            float& density = column->density[index];
                            Ogre::Real value = true == dig ? std::max(static_cast<Ogre::Real>(density), -sphere) : std::min(static_cast<Ogre::Real>(density), sphere);
                            // The bottom stays solid, the top stays air
                            if (u <= 1)
                            {
                                value = std::min(value, -voxel);
                            }
                            else if (u >= q - 2)
                            {
                                value = std::max(value, voxel);
                            }
                            const float stored = awayFromZero(value, voxel);
                            if (stored != density)
                            {
                                density = stored;
                                touched = true;
                            }
                        }
                    }
                }

                if (true == created)
                {
                    // A new column replaces the terrain in this frame: mesh, collision and then the hole
                    this->ensureRootNode();
                    this->rebuildColumn(planetTerraComponent, *column, true);
                    changed = true;
                }
                else if (true == touched)
                {
                    column->dirty = true;
                    changed = true;
                }
            }
        }
        return changed;
    }

    // =========================================================================
    //  Surface Nets
    // =========================================================================

    void PlanetDigComponent::buildColumnMesh(PlanetTerraComponent* planetTerraComponent, const Column& column, Mesh& outMesh) const
    {
        outMesh = Mesh();
        const Site& site = this->sites[column.site];
        const Ogre::Real voxel = site.voxelSize;
        const Ogre::Real invTexture = 1.0f / std::max(0.25f, this->textureScale->getReal());

        // Planet material: the texture coordinates of the terrain. Top faces get the terrain UV1 (seamless towards the ground around),
        // walls the same tile size projected sideways. The tangent of the top faces follows the terrain UV1 (normal maps match).
        bool planetUv = false;
        Ogre::Real invTile = invTexture;
        Ogre::Vector3 topTangent = site.axisX;
        Ogre::Vector3 topBitangent = site.axisY;
        if (true == this->usePlanetMaterial->getBool() && nullptr != planetTerraComponent)
        {
            Ogre::Vector2 uv0Centre, uv1Centre, uv1X, uv1Y, unused;
            Ogre::Real tileSize = 1.0f;
            if (true == planetTerraComponent->getLodTerrainUv(column.centre, uv0Centre, uv1Centre, tileSize) && true == planetTerraComponent->getLodTerrainUv(column.centre + site.axisX, unused, uv1X, tileSize) &&
                true == planetTerraComponent->getLodTerrainUv(column.centre + site.axisY, unused, uv1Y, tileSize))
            {
                planetUv = true;
                invTile = 1.0f / std::max(0.1f, tileSize);
                // UV1 change per metre along axisX (a, c) and axisY (b, d); inverted: the directions of +u and +v
                const Ogre::Real a = uv1X.x - uv1Centre.x;
                const Ogre::Real b = uv1Y.x - uv1Centre.x;
                const Ogre::Real c = uv1X.y - uv1Centre.y;
                const Ogre::Real d = uv1Y.y - uv1Centre.y;
                const Ogre::Real determinant = a * d - b * c;
                if (std::abs(determinant) > 1e-8f)
                {
                    topTangent = (site.axisX * d - site.axisY * c) / determinant;
                    topBitangent = (site.axisY * a - site.axisX * b) / determinant;
                }
            }
        }
        const int p = CELLS + 3;
        const int q = column.cellsZ + 3;
        const int cellsXY = p - 1;
        const int cellsZ = q - 1;

        auto density = [this, &column](int s, int t, int u) -> Ogre::Real
        {
            return column.density[this->sampleIndex(column, s, t, u)];
        };
        // Grid coordinates (in voxels, may be fractional) to a planet-local position
        auto gridToLocal = [&site, &column, voxel](Ogre::Real s, Ogre::Real t, Ogre::Real u) -> Ogre::Vector3
        {
            return site.origin + site.axisX * ((static_cast<Ogre::Real>(column.cellX) + s - 1.0f) * voxel) + site.axisY * ((static_cast<Ogre::Real>(column.cellY) + t - 1.0f) * voxel) +
                   site.up * ((static_cast<Ogre::Real>(column.baseZ) + u - 1.0f) * voxel);
        };

        // 1) One vertex per cell with a sign change: mean of the edge crossings
        static const int EDGES[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
        std::vector<int> cellVertex(static_cast<size_t>(cellsXY) * static_cast<size_t>(cellsXY) * static_cast<size_t>(cellsZ), -1);
        auto cellIndex = [cellsXY](int cx, int cy, int cz) -> size_t
        {
            return (static_cast<size_t>(cz) * static_cast<size_t>(cellsXY) + static_cast<size_t>(cy)) * static_cast<size_t>(cellsXY) + static_cast<size_t>(cx);
        };

        std::vector<Ogre::Vector3> positions;
        Ogre::Vector3 aabbMin(std::numeric_limits<Ogre::Real>::max());
        Ogre::Vector3 aabbMax(-std::numeric_limits<Ogre::Real>::max());

        for (int cz = 0; cz < cellsZ; ++cz)
        {
            for (int cy = 0; cy < cellsXY; ++cy)
            {
                for (int cx = 0; cx < cellsXY; ++cx)
                {
                    Ogre::Real corner[8];
                    int solid = 0;
                    for (int c = 0; c < 8; ++c)
                    {
                        corner[c] = density(cx + (c & 1), cy + ((c >> 1) & 1), cz + ((c >> 2) & 1));
                        if (corner[c] < 0.0f)
                        {
                            ++solid;
                        }
                    }
                    if (0 == solid || 8 == solid)
                    {
                        continue;
                    }

                    Ogre::Vector3 sum = Ogre::Vector3::ZERO;
                    int crossings = 0;
                    for (int e = 0; e < 12; ++e)
                    {
                        const int a = EDGES[e][0];
                        const int b = EDGES[e][1];
                        if ((corner[a] < 0.0f) == (corner[b] < 0.0f))
                        {
                            continue;
                        }
                        const Ogre::Real f = corner[a] / (corner[a] - corner[b]);
                        const Ogre::Vector3 pa(static_cast<Ogre::Real>(a & 1), static_cast<Ogre::Real>((a >> 1) & 1), static_cast<Ogre::Real>((a >> 2) & 1));
                        const Ogre::Vector3 pb(static_cast<Ogre::Real>(b & 1), static_cast<Ogre::Real>((b >> 1) & 1), static_cast<Ogre::Real>((b >> 2) & 1));
                        sum += pa + (pb - pa) * f;
                        ++crossings;
                    }
                    const Ogre::Vector3 inCell = sum / static_cast<Ogre::Real>(crossings);
                    const Ogre::Vector3 position = gridToLocal(static_cast<Ogre::Real>(cx) + inCell.x, static_cast<Ogre::Real>(cy) + inCell.y, static_cast<Ogre::Real>(cz) + inCell.z);

                    // Normal = density gradient (points into the air), from the cell corners
                    const Ogre::Real gx = (corner[1] + corner[3] + corner[5] + corner[7]) - (corner[0] + corner[2] + corner[4] + corner[6]);
                    const Ogre::Real gy = (corner[2] + corner[3] + corner[6] + corner[7]) - (corner[0] + corner[1] + corner[4] + corner[5]);
                    const Ogre::Real gz = (corner[4] + corner[5] + corner[6] + corner[7]) - (corner[0] + corner[1] + corner[2] + corner[3]);
                    Ogre::Vector3 normal = site.axisX * gx + site.axisY * gy + site.up * gz;
                    if (normal.squaredLength() < 1e-12f)
                    {
                        normal = site.up;
                    }
                    normal.normalise();

                    // Box mapping on the site grid: projection along the dominant axis
                    const Ogre::Real gridX = (static_cast<Ogre::Real>(column.cellX + cx - 1) + inCell.x) * voxel;
                    const Ogre::Real gridY = (static_cast<Ogre::Real>(column.cellY + cy - 1) + inCell.y) * voxel;
                    const Ogre::Real gridZ = (static_cast<Ogre::Real>(column.baseZ + cz - 1) + inCell.z) * voxel;
                    const Ogre::Real ax = std::abs(gx);
                    const Ogre::Real ay = std::abs(gy);
                    const Ogre::Real az = std::abs(gz);
                    Ogre::Vector2 uv0;
                    Ogre::Vector2 uv1;
                    Ogre::Vector3 tangent;
                    Ogre::Vector3 bitangent;
                    const bool top = az >= ax && az >= ay;
                    if (true == top)
                    {
                        uv1 = Ogre::Vector2(gridX * invTile, gridY * invTile);
                        tangent = site.axisX;
                        bitangent = site.axisY;
                    }
                    else if (ax >= ay)
                    {
                        uv1 = Ogre::Vector2(gridY * invTile, gridZ * invTile);
                        tangent = site.axisY;
                        bitangent = site.up;
                    }
                    else
                    {
                        uv1 = Ogre::Vector2(gridX * invTile, gridZ * invTile);
                        tangent = site.axisX;
                        bitangent = site.up;
                    }
                    uv0 = uv1;
                    if (true == planetUv)
                    {
                        Ogre::Vector2 terrainUv1;
                        Ogre::Real tileSize = 1.0f;
                        planetTerraComponent->getLodTerrainUv(position, uv0, terrainUv1, tileSize);
                        if (true == top)
                        {
                            uv1 = terrainUv1;
                            tangent = topTangent;
                            bitangent = topBitangent;
                        }
                    }
                    tangent = tangent - normal * normal.dotProduct(tangent);
                    if (tangent.squaredLength() < 1e-12f)
                    {
                        tangent = normal.perpendicular();
                    }
                    tangent.normalise();
                    const Ogre::Real handedness = normal.crossProduct(tangent).dotProduct(bitangent) < 0.0f ? -1.0f : 1.0f;

                    const Ogre::Vector3 relative = position - column.centre;
                    aabbMin.makeFloor(relative);
                    aabbMax.makeCeil(relative);

                    cellVertex[cellIndex(cx, cy, cz)] = static_cast<int>(positions.size());
                    positions.push_back(position);

                    outMesh.vertices.push_back(relative.x);
                    outMesh.vertices.push_back(relative.y);
                    outMesh.vertices.push_back(relative.z);
                    outMesh.vertices.push_back(normal.x);
                    outMesh.vertices.push_back(normal.y);
                    outMesh.vertices.push_back(normal.z);
                    outMesh.vertices.push_back(tangent.x);
                    outMesh.vertices.push_back(tangent.y);
                    outMesh.vertices.push_back(tangent.z);
                    outMesh.vertices.push_back(handedness);
                    outMesh.vertices.push_back(uv0.x);
                    outMesh.vertices.push_back(uv0.y);
                    outMesh.vertices.push_back(uv1.x);
                    outMesh.vertices.push_back(uv1.y);

                    outMesh.collisionVertices.push_back(position.x);
                    outMesh.collisionVertices.push_back(position.y);
                    outMesh.collisionVertices.push_back(position.z);
                }
            }
        }
        outMesh.aabbMin = aabbMin;
        outMesh.aabbMax = aabbMax;

        // 2) One quad per edge with a sign change, from the four cells around it. Only the edges that start inside the footprint
        //    belong to this column (the neighbour owns the others), so the columns meet without gaps or double faces.
        //    Wanted facing: towards the air, i.e. +axis where the lower sample is solid.
        // The four cells around an edge in the order of the two other axes: (a-, b-), (a+, b-), (a+, b+), (a-, b+). The site frame
        // (axisX, axisY, up) is right handed, so this order faces +x for x edges, -y for y edges and +z for z edges. The quad is flipped
        // where the solid side is the other one, the same rule in every column, so neighbouring columns never disagree.
        auto addQuad = [&outMesh, &positions](int c0, int c1, int c2, int c3, bool flip)
        {
            if (c0 < 0 || c1 < 0 || c2 < 0 || c3 < 0)
            {
                return;
            }
            if (true == flip)
            {
                std::swap(c1, c3);
            }
            // Split along the shorter diagonal (fewer slivers)
            if (positions[c0].squaredDistance(positions[c2]) <= positions[c1].squaredDistance(positions[c3]))
            {
                const Ogre::uint32 triangles[6] = {static_cast<Ogre::uint32>(c0), static_cast<Ogre::uint32>(c1), static_cast<Ogre::uint32>(c2), static_cast<Ogre::uint32>(c0), static_cast<Ogre::uint32>(c2), static_cast<Ogre::uint32>(c3)};
                outMesh.indices.insert(outMesh.indices.end(), triangles, triangles + 6);
            }
            else
            {
                const Ogre::uint32 triangles[6] = {static_cast<Ogre::uint32>(c0), static_cast<Ogre::uint32>(c1), static_cast<Ogre::uint32>(c3), static_cast<Ogre::uint32>(c1), static_cast<Ogre::uint32>(c2), static_cast<Ogre::uint32>(c3)};
                outMesh.indices.insert(outMesh.indices.end(), triangles, triangles + 6);
            }
        };

        for (int u = 0; u < q - 1; ++u)
        {
            for (int t = 1; t <= CELLS; ++t)
            {
                for (int s = 1; s <= CELLS; ++s)
                {
                    const Ogre::Real d0 = density(s, t, u);
                    const bool solid0 = d0 < 0.0f;

                    // Edge along x
                    if (u >= 1 && solid0 != (density(s + 1, t, u) < 0.0f))
                    {
                        addQuad(cellVertex[cellIndex(s, t - 1, u - 1)], cellVertex[cellIndex(s, t, u - 1)], cellVertex[cellIndex(s, t, u)], cellVertex[cellIndex(s, t - 1, u)], false == solid0);
                    }
                    // Edge along y
                    if (u >= 1 && solid0 != (density(s, t + 1, u) < 0.0f))
                    {
                        addQuad(cellVertex[cellIndex(s - 1, t, u - 1)], cellVertex[cellIndex(s, t, u - 1)], cellVertex[cellIndex(s, t, u)], cellVertex[cellIndex(s - 1, t, u)], true == solid0);
                    }
                    // Edge along z
                    if (solid0 != (density(s, t, u + 1) < 0.0f))
                    {
                        addQuad(cellVertex[cellIndex(s - 1, t - 1, u)], cellVertex[cellIndex(s, t - 1, u)], cellVertex[cellIndex(s, t, u)], cellVertex[cellIndex(s - 1, t, u)], false == solid0);
                    }
                }
            }
        }
    }

    void PlanetDigComponent::rebuildColumn(PlanetTerraComponent* planetTerraComponent, Column& column, bool first)
    {
        const Site& site = this->sites[column.site];
        const Ogre::Real columnSize = static_cast<Ogre::Real>(CELLS) * site.voxelSize;

        Mesh mesh;
        this->buildColumnMesh(planetTerraComponent, column, mesh);

        // Collision first (in this frame), so nothing standing on the ground drops when the terrain goes
        const Ogre::Real boundingRadius = columnSize * 0.75f + static_cast<Ogre::Real>(column.cellsZ) * site.voxelSize;
        if (false == mesh.indices.empty())
        {
            std::vector<int> collisionIndices(mesh.indices.begin(), mesh.indices.end());
            planetTerraComponent->setUndergroundCollision(column.id, mesh.collisionVertices, collisionIndices, column.centre, boundingRadius, true);
        }
        else
        {
            planetTerraComponent->removeUndergroundCollision(column.id);
        }

        this->createColumnRender(planetTerraComponent, column, mesh);

        if (true == first)
        {
            const Ogre::Vector3 footprintCentre = site.origin + site.axisX * (static_cast<Ogre::Real>(column.cellX) * site.voxelSize + columnSize * 0.5f) + site.axisY * (static_cast<Ogre::Real>(column.cellY) * site.voxelSize + columnSize * 0.5f);
            // The hole is measured on the base sphere: the footprint (on the site plane) scaled to it
            const Ogre::Real toSphere = planetTerraComponent->getPlanetTerra()->getRadius() / std::max(1.0f, footprintCentre.length());
            const Ogre::Real half = (columnSize * 0.5f + HOLE_OVERLAP) * toSphere;
            // keepBorderQuads: the terrain keeps every quad that reaches out of the footprints, so no gap opens between terrain and column
            planetTerraComponent->setSurfaceHole(column.id, footprintCentre.normalisedCopy(), site.axisX, half, half, half * 1.5f + 2.0f, std::max(1.0f, this->maxDigDepth->getReal()) + 20.0f, std::max(site.voxelSize, HOLE_SKIRT_MARGIN), true);
        }
        column.dirty = false;
    }

    // =========================================================================
    //  Rendering
    // =========================================================================

    void PlanetDigComponent::createColumnRender(PlanetTerraComponent* planetTerraComponent, Column& column, Mesh& mesh)
    {
        // The new mesh is created before the old one goes (render commands keep their order): no flicker
        std::shared_ptr<ColumnRender> oldRender = column.render;
        std::shared_ptr<ColumnRender> columnRender = std::make_shared<ColumnRender>();
        column.render = columnRender;

        if (false == mesh.indices.empty())
        {
            Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
            const unsigned int visibilityFlags = this->gameObjectPtr->getRenderCategoryId();
            const Ogre::String datablockName = this->datablock->getString();
            // The planet terrain datablock is read on the render thread (the LOD chunks use the one of the planet item)
            PlanetTerra* planetTerra = true == this->usePlanetMaterial->getBool() && nullptr != planetTerraComponent ? planetTerraComponent->getPlanetTerra() : nullptr;
            const bool shadows = this->castShadows->getBool();
            const Ogre::String meshName = "PlanetDig_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_" + Ogre::StringConverter::toString(this->meshCounter++);
            const Ogre::Vector3 origin = column.centre;
            const Ogre::Vector3 aabbMin = mesh.aabbMin;
            const Ogre::Vector3 aabbMax = mesh.aabbMax;
            columnRender->meshName = meshName;

            NOWA::GraphicsModule::RenderCommand renderCommand =
                [this, sceneManager, columnRender, origin, meshName, datablockName, planetTerra, shadows, visibilityFlags, vertices = std::move(mesh.vertices), indices = std::move(mesh.indices), aabbMin, aabbMax]()
            {
                if (nullptr == this->rootNode)
                {
                    return;
                }

                Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingleton().getHlmsManager();
                Ogre::HlmsDatablock* datablock = nullptr;
                if (nullptr != planetTerra && nullptr != planetTerra->getItem() && planetTerra->getItem()->getNumSubItems() > 0)
                {
                    datablock = planetTerra->getItem()->getSubItem(0)->getDatablock();
                }
                Ogre::Hlms* hlmsPbs = hlmsManager->getHlms(Ogre::HLMS_PBS);
                if (nullptr == datablock && nullptr != hlmsPbs)
                {
                    datablock = hlmsPbs->getDatablock(datablockName);
                }

                Ogre::VaoManager* vaoManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getVaoManager();

                const size_t vertexCount = vertices.size() / 14u;
                float* vertexData = reinterpret_cast<float*>(OGRE_MALLOC_SIMD(vertices.size() * sizeof(float), Ogre::MEMCATEGORY_GEOMETRY));
                std::memcpy(vertexData, vertices.data(), vertices.size() * sizeof(float));
                Ogre::uint32* indexData = reinterpret_cast<Ogre::uint32*>(OGRE_MALLOC_SIMD(indices.size() * sizeof(Ogre::uint32), Ogre::MEMCATEGORY_GEOMETRY));
                std::memcpy(indexData, indices.data(), indices.size() * sizeof(Ogre::uint32));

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
                    // keepAsShadow true: Ogre owns the memory from now on
                    vertexBuffer = vaoManager->createVertexBuffer(elements, vertexCount, Ogre::BT_IMMUTABLE, vertexData, true);
                }
                catch (const Ogre::Exception& e)
                {
                    OGRE_FREE_SIMD(vertexData, Ogre::MEMCATEGORY_GEOMETRY);
                    OGRE_FREE_SIMD(indexData, Ogre::MEMCATEGORY_GEOMETRY);
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetDigComponent] createVertexBuffer failed: " + e.getDescription());
                    return;
                }
                try
                {
                    indexBuffer = vaoManager->createIndexBuffer(Ogre::IndexBufferPacked::IT_32BIT, indices.size(), Ogre::BT_IMMUTABLE, indexData, true);
                }
                catch (const Ogre::Exception& e)
                {
                    OGRE_FREE_SIMD(indexData, Ogre::MEMCATEGORY_GEOMETRY);
                    vaoManager->destroyVertexBuffer(vertexBuffer);
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetDigComponent] createIndexBuffer failed: " + e.getDescription());
                    return;
                }

                Ogre::VertexBufferPackedVec vertexBuffers;
                vertexBuffers.push_back(vertexBuffer);
                Ogre::VertexArrayObject* vao = vaoManager->createVertexArrayObject(vertexBuffers, indexBuffer, Ogre::OT_TRIANGLE_LIST);

                Ogre::MeshPtr ogreMesh = Ogre::MeshManager::getSingleton().createManual(meshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME, &NOWA::gDummyMeshLoader);
                ogreMesh->_setVaoManager(vaoManager);
                Ogre::SubMesh* subMesh = ogreMesh->createSubMesh();
                subMesh->mVao[Ogre::VpNormal].push_back(vao);
                subMesh->mVao[Ogre::VpShadow].push_back(vao);
                if (nullptr != datablock && nullptr != datablock->getNameStr())
                {
                    subMesh->mMaterialName = *datablock->getNameStr();
                }
                Ogre::Aabb bounds;
                bounds.setExtents(aabbMin, aabbMax);
                ogreMesh->_setBounds(bounds, false);
                ogreMesh->_setBoundingSphereRadius(bounds.getRadius());

                columnRender->node = this->rootNode->createChildSceneNode(Ogre::SCENE_DYNAMIC, origin);

                Ogre::Item* item = sceneManager->createItem(ogreMesh, Ogre::SCENE_DYNAMIC);
                item->setName(meshName + "_Item");
                if (nullptr != datablock)
                {
                    item->getSubItem(0)->setDatablock(datablock);
                }
                item->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_MESH);
                item->setCastShadows(shadows);
                // Not hit by picking or ray queries
                item->setQueryFlags(0u);
                item->setVisibilityFlags(visibilityFlags);

                columnRender->node->attachObject(item);
                columnRender->item = item;
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "PlanetDigComponent::createColumn");
        }

        this->destroyColumnRender(oldRender);
    }

    void PlanetDigComponent::destroyColumnRender(const std::shared_ptr<ColumnRender>& columnRender)
    {
        if (nullptr == columnRender)
        {
            return;
        }
        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();

        NOWA::GraphicsModule::RenderCommand renderCommand = [sceneManager, columnRender]()
        {
            if (nullptr != columnRender->item)
            {
                if (nullptr != columnRender->item->getParentSceneNode())
                {
                    columnRender->item->detachFromParent();
                }
                sceneManager->destroyItem(columnRender->item);
                columnRender->item = nullptr;
            }
            if (nullptr != columnRender->node)
            {
                sceneManager->destroySceneNode(columnRender->node);
                columnRender->node = nullptr;
            }
            if (false == columnRender->meshName.empty())
            {
                Ogre::ResourcePtr mesh = Ogre::MeshManager::getSingleton().getByName(columnRender->meshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
                if (false == mesh.isNull())
                {
                    Ogre::MeshManager::getSingleton().remove(mesh->getHandle());
                }
                columnRender->meshName.clear();
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "PlanetDigComponent::destroyColumn");
    }

    void PlanetDigComponent::ensureRootNode(void)
    {
        if (nullptr != this->rootNode)
        {
            return;
        }
        Ogre::SceneNode* planetNode = this->gameObjectPtr->getSceneNode();
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, planetNode]()
        {
            this->rootNode = planetNode->createChildSceneNode(Ogre::SCENE_DYNAMIC);
            this->rootNode->setName(this->gameObjectPtr->getName() + "_PlanetDig");
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PlanetDigComponent::ensureRootNode");
    }

    void PlanetDigComponent::destroyRootNode(void)
    {
        if (nullptr == this->rootNode)
        {
            return;
        }
        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, sceneManager]()
        {
            sceneManager->destroySceneNode(this->rootNode);
            this->rootNode = nullptr;
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PlanetDigComponent::destroyRootNode");
    }

    // =========================================================================
    //  Update, public API
    // =========================================================================

    void PlanetDigComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (true == notSimulating)
        {
            return;
        }
        PlanetTerraComponent* planetTerraComponent = this->findPlanetTerraComponent();
        if (nullptr == planetTerraComponent || nullptr == planetTerraComponent->getPlanetTerra())
        {
            return;
        }

        // The saved digging comes back as soon as the LOD (and with it the terrain height) runs, a few operations per frame
        if (true == planetTerraComponent->isLodActive())
        {
            if (false == this->operationsLoaded)
            {
                this->loadOperations();
            }
            this->replayOperations(planetTerraComponent, REPLAY_PER_FRAME);
        }

        if (true == this->operationsDirty)
        {
            this->saveTimer -= dt;
            if (this->saveTimer <= 0.0f)
            {
                this->saveOperations();
            }
        }

        if (true == this->columns.empty())
        {
            return;
        }

        unsigned int rebuilt = 0u;
        const unsigned int budget = std::max(1u, this->rebuildsPerFrame->getUInt());
        for (auto& entry : this->columns)
        {
            if (rebuilt >= budget)
            {
                break;
            }
            if (true == entry.second.dirty)
            {
                this->rebuildColumn(planetTerraComponent, entry.second, false);
                ++rebuilt;
            }
        }
    }

    bool PlanetDigComponent::dig(const Ogre::Vector3& worldPosition, Ogre::Real radius)
    {
        return this->applySphere(worldPosition, radius, true);
    }

    bool PlanetDigComponent::fill(const Ogre::Vector3& worldPosition, Ogre::Real radius)
    {
        return this->applySphere(worldPosition, radius, false);
    }

    void PlanetDigComponent::reset(void)
    {
        this->clearColumns();
        this->operations.clear();
        this->appliedOperations = 0u;
        this->operationsDirty = false;
        // Nothing to load any more: the original terrain also next time
        this->operationsLoaded = true;
        if (true == this->saveDigging->getBool())
        {
            std::error_code errorCode;
            std::filesystem::remove(std::filesystem::path(this->getDigFilePath()), errorCode);
        }
    }

    void PlanetDigComponent::saveNow(void)
    {
        if (true == this->operationsDirty)
        {
            this->saveOperations();
        }
    }

    unsigned int PlanetDigComponent::getOperationCount(void) const
    {
        return static_cast<unsigned int>(this->operations.size());
    }

    void PlanetDigComponent::replayOperations(PlanetTerraComponent* planetTerraComponent, size_t maxCount)
    {
        size_t replayed = 0u;
        while (this->appliedOperations < this->operations.size() && (0u == maxCount || replayed < maxCount))
        {
            const DigOperation& operation = this->operations[this->appliedOperations];
            this->applySphereLocal(planetTerraComponent, operation.local, operation.radius, operation.dig);
            ++this->appliedOperations;
            ++replayed;
        }
    }

    Ogre::String PlanetDigComponent::getDigFilePath(void) const
    {
        return Core::getSingletonPtr()->getCurrentProjectPath() + "/" + Core::getSingletonPtr()->getSceneName() + "/" + this->gameObjectPtr->getName() + "_PlanetDig_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + ".dig";
    }

    void PlanetDigComponent::loadOperations(void)
    {
        this->operationsLoaded = true;
        this->operations.clear();
        this->appliedOperations = 0u;
        this->operationsDirty = false;
        if (false == this->saveDigging->getBool())
        {
            return;
        }

        std::ifstream in(this->getDigFilePath(), std::ios::binary);
        if (false == in.is_open())
        {
            return;
        }
        // Layout: magic, version, count, then per operation x y z radius (float) and 1 byte dig (1) / fill (0)
        uint32_t magic = 0u;
        uint32_t version = 0u;
        uint32_t count = 0u;
        in.read(reinterpret_cast<char*>(&magic), sizeof(magic));
        in.read(reinterpret_cast<char*>(&version), sizeof(version));
        in.read(reinterpret_cast<char*>(&count), sizeof(count));
        if (false == in.good() || DIG_FILE_MAGIC != magic || DIG_FILE_VERSION != version)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetDigComponent] Unknown dig file, ignored: " + this->getDigFilePath());
            return;
        }
        count = std::min(count, static_cast<uint32_t>(MAX_OPERATIONS));
        this->operations.reserve(count);
        for (uint32_t i = 0u; i < count; ++i)
        {
            float values[4];
            uint8_t dig = 1u;
            in.read(reinterpret_cast<char*>(values), sizeof(values));
            in.read(reinterpret_cast<char*>(&dig), sizeof(dig));
            if (false == in.good())
            {
                break;
            }
            DigOperation operation;
            operation.local = Ogre::Vector3(values[0], values[1], values[2]);
            operation.radius = Ogre::Math::Clamp(static_cast<Ogre::Real>(values[3]), 0.1f, MAX_SPHERE_RADIUS);
            operation.dig = 0u != dig;
            this->operations.push_back(operation);
        }
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[PlanetDigComponent] Loaded " + Ogre::StringConverter::toString(this->operations.size()) + " dig operations for '" + this->gameObjectPtr->getName() + "'.");
    }

    void PlanetDigComponent::saveOperations(void)
    {
        this->operationsDirty = false;
        this->saveTimer = 0.0f;
        if (false == this->saveDigging->getBool())
        {
            return;
        }

        const Ogre::String path = this->getDigFilePath();
        if (true == this->operations.empty())
        {
            std::error_code errorCode;
            std::filesystem::remove(std::filesystem::path(path), errorCode);
            return;
        }

        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (false == out.is_open())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[PlanetDigComponent] Cannot write the dig file: " + path);
            return;
        }
        const uint32_t magic = DIG_FILE_MAGIC;
        const uint32_t version = DIG_FILE_VERSION;
        const uint32_t count = static_cast<uint32_t>(this->operations.size());
        out.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
        out.write(reinterpret_cast<const char*>(&version), sizeof(version));
        out.write(reinterpret_cast<const char*>(&count), sizeof(count));
        for (const DigOperation& operation : this->operations)
        {
            const float values[4] = {operation.local.x, operation.local.y, operation.local.z, operation.radius};
            const uint8_t dig = true == operation.dig ? 1u : 0u;
            out.write(reinterpret_cast<const char*>(values), sizeof(values));
            out.write(reinterpret_cast<const char*>(&dig), sizeof(dig));
        }
    }

    void PlanetDigComponent::clearColumns(void)
    {
        PlanetTerraComponent* planetTerraComponent = this->findPlanetTerraComponent();
        const bool hadColumns = false == this->columns.empty();
        for (auto& entry : this->columns)
        {
            if (nullptr != planetTerraComponent)
            {
                planetTerraComponent->removeSurfaceHole(entry.second.id);
                planetTerraComponent->removeUndergroundCollision(entry.second.id);
            }
            this->destroyColumnRender(entry.second.render);
        }
        this->columns.clear();
        this->sites.clear();
        this->nextColumnId = 0ul;

        if (true == hadColumns)
        {
            // An empty command after the destroys: when it ran, all of them ran
            NOWA::GraphicsModule::RenderCommand renderCommand = []()
            {
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "PlanetDigComponent::reset");
        }
    }

    unsigned int PlanetDigComponent::getColumnCount(void) const
    {
        return static_cast<unsigned int>(this->columns.size());
    }

    // =========================================================================
    //  Attributes
    // =========================================================================

    void PlanetDigComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (PlanetDigComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (PlanetDigComponent::AttrVoxelSize() == attribute->getName())
        {
            this->setVoxelSize(attribute->getReal());
        }
        else if (PlanetDigComponent::AttrMaxDigDepth() == attribute->getName())
        {
            this->setMaxDigDepth(attribute->getReal());
        }
        else if (PlanetDigComponent::AttrMaxColumns() == attribute->getName())
        {
            this->setMaxColumns(attribute->getUInt());
        }
        else if (PlanetDigComponent::AttrRebuildsPerFrame() == attribute->getName())
        {
            this->setRebuildsPerFrame(attribute->getUInt());
        }
        else if (PlanetDigComponent::AttrUsePlanetMaterial() == attribute->getName())
        {
            this->setUsePlanetMaterial(attribute->getBool());
        }
        else if (PlanetDigComponent::AttrDatablock() == attribute->getName())
        {
            this->setDatablockName(attribute->getString());
        }
        else if (PlanetDigComponent::AttrTextureScale() == attribute->getName())
        {
            this->setTextureScale(attribute->getReal());
        }
        else if (PlanetDigComponent::AttrCastShadows() == attribute->getName())
        {
            this->setCastShadows(attribute->getBool());
        }
        else if (PlanetDigComponent::AttrSaveDigging() == attribute->getName())
        {
            this->setSaveDigging(attribute->getBool());
        }
    }

    void PlanetDigComponent::writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc)
    {
        GameObjectComponent::writeXML(propertiesXML, doc);

        auto writeProperty = [&doc, propertiesXML](const char* type, const Ogre::String& attributeName, const Ogre::String& data)
        {
            xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", type));
            propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, attributeName)));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, data)));
            propertiesXML->append_node(propertyXML);
        };

        writeProperty("12", PlanetDigComponent::AttrActivated(), Ogre::StringConverter::toString(this->activated->getBool()));
        writeProperty("6", PlanetDigComponent::AttrVoxelSize(), Ogre::StringConverter::toString(this->voxelSize->getReal()));
        writeProperty("6", PlanetDigComponent::AttrMaxDigDepth(), Ogre::StringConverter::toString(this->maxDigDepth->getReal()));
        writeProperty("2", PlanetDigComponent::AttrMaxColumns(), Ogre::StringConverter::toString(this->maxColumns->getUInt()));
        writeProperty("2", PlanetDigComponent::AttrRebuildsPerFrame(), Ogre::StringConverter::toString(this->rebuildsPerFrame->getUInt()));
        writeProperty("12", PlanetDigComponent::AttrUsePlanetMaterial(), Ogre::StringConverter::toString(this->usePlanetMaterial->getBool()));
        writeProperty("7", PlanetDigComponent::AttrDatablock(), this->datablock->getString());
        writeProperty("6", PlanetDigComponent::AttrTextureScale(), Ogre::StringConverter::toString(this->textureScale->getReal()));
        writeProperty("12", PlanetDigComponent::AttrCastShadows(), Ogre::StringConverter::toString(this->castShadows->getBool()));
        writeProperty("12", PlanetDigComponent::AttrSaveDigging(), Ogre::StringConverter::toString(this->saveDigging->getBool()));
    }

    void PlanetDigComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);
    }

    bool PlanetDigComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void PlanetDigComponent::setVoxelSize(Ogre::Real voxelSize)
    {
        this->voxelSize->setValue(Ogre::Math::Clamp(voxelSize, 0.1f, 4.0f));
        // The grid of all columns depends on it: built again from the remembered operations
        this->clearColumns();
        this->appliedOperations = 0u;
    }

    Ogre::Real PlanetDigComponent::getVoxelSize(void) const
    {
        return this->voxelSize->getReal();
    }

    void PlanetDigComponent::setMaxDigDepth(Ogre::Real maxDigDepth)
    {
        this->maxDigDepth->setValue(Ogre::Math::Clamp(maxDigDepth, 1.0f, 200.0f));
    }

    Ogre::Real PlanetDigComponent::getMaxDigDepth(void) const
    {
        return this->maxDigDepth->getReal();
    }

    void PlanetDigComponent::setMaxColumns(unsigned int maxColumns)
    {
        this->maxColumns->setValue(std::max(1u, std::min(maxColumns, 4096u)));
    }

    unsigned int PlanetDigComponent::getMaxColumns(void) const
    {
        return this->maxColumns->getUInt();
    }

    void PlanetDigComponent::setRebuildsPerFrame(unsigned int rebuildsPerFrame)
    {
        this->rebuildsPerFrame->setValue(std::max(1u, std::min(rebuildsPerFrame, 16u)));
    }

    unsigned int PlanetDigComponent::getRebuildsPerFrame(void) const
    {
        return this->rebuildsPerFrame->getUInt();
    }

    void PlanetDigComponent::setUsePlanetMaterial(bool usePlanetMaterial)
    {
        this->usePlanetMaterial->setValue(usePlanetMaterial);
        for (auto& entry : this->columns)
        {
            entry.second.dirty = true;
        }
    }

    bool PlanetDigComponent::getUsePlanetMaterial(void) const
    {
        return this->usePlanetMaterial->getBool();
    }

    void PlanetDigComponent::setDatablockName(const Ogre::String& datablockName)
    {
        this->datablock->setValue(datablockName);
        for (auto& entry : this->columns)
        {
            entry.second.dirty = true;
        }
    }

    Ogre::String PlanetDigComponent::getDatablockName(void) const
    {
        return this->datablock->getString();
    }

    void PlanetDigComponent::setTextureScale(Ogre::Real scale)
    {
        this->textureScale->setValue(Ogre::Math::Clamp(scale, 0.25f, 100.0f));
        for (auto& entry : this->columns)
        {
            entry.second.dirty = true;
        }
    }

    Ogre::Real PlanetDigComponent::getTextureScale(void) const
    {
        return this->textureScale->getReal();
    }

    void PlanetDigComponent::setCastShadows(bool castShadows)
    {
        this->castShadows->setValue(castShadows);
        for (auto& entry : this->columns)
        {
            entry.second.dirty = true;
        }
    }

    bool PlanetDigComponent::getCastShadows(void) const
    {
        return this->castShadows->getBool();
    }

    void PlanetDigComponent::setSaveDigging(bool saveDigging)
    {
        this->saveDigging->setValue(saveDigging);
    }

    bool PlanetDigComponent::getSaveDigging(void) const
    {
        return this->saveDigging->getBool();
    }

    // =========================================================================
    //  Lua
    // =========================================================================

    PlanetDigComponent* getPlanetDigComponent(GameObject* gameObject)
    {
        return NOWA::makeStrongPtr(gameObject->getComponent<PlanetDigComponent>()).get();
    }

    PlanetDigComponent* getPlanetDigComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return NOWA::makeStrongPtr(gameObject->getComponentFromName<PlanetDigComponent>(name)).get();
    }

    void PlanetDigComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        luabind::module(lua)[luabind::class_<PlanetDigComponent, GameObjectComponent>("PlanetDigComponent")
                .def("setActivated", &PlanetDigComponent::setActivated)
                .def("isActivated", &PlanetDigComponent::isActivated)
                .def("dig", &PlanetDigComponent::dig)
                .def("fill", &PlanetDigComponent::fill)
                .def("reset", &PlanetDigComponent::reset)
                .def("saveNow", &PlanetDigComponent::saveNow)
                .def("getOperationCount", &PlanetDigComponent::getOperationCount)
                .def("getColumnCount", &PlanetDigComponent::getColumnCount)];

        LuaScriptApi::getInstance()->addClassToCollection("PlanetDigComponent", "class inherits GameObjectComponent", getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("PlanetDigComponent", "void setActivated(bool activated)", "Allows or forbids digging and filling.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetDigComponent", "bool isActivated()", "Gets whether digging and filling is allowed.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetDigComponent", "bool dig(Vector3 worldPosition, number radius)",
            "Removes the ground in a sphere (radius in metres, at most 20). Returns false if nothing could be dug (not simulating, Max Columns reached).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetDigComponent", "bool fill(Vector3 worldPosition, number radius)", "Adds ground in a sphere (radius in metres, at most 20).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetDigComponent", "void reset()", "Removes all dug ground, the original terrain comes back (with 'Save Digging' also the saved digging).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetDigComponent", "void saveNow()", "Writes the digging now, e.g. at a save point (otherwise 2 s after the last change and when the simulation stops).");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetDigComponent", "number getOperationCount()", "Gets the number of remembered dig and fill operations.");
        LuaScriptApi::getInstance()->addClassToCollection("PlanetDigComponent", "number getColumnCount()", "Gets the number of voxel columns that exist right now.");

        gameObjectClass.def("getPlanetDigComponent", (PlanetDigComponent * (*)(GameObject*)) & getPlanetDigComponent);
        gameObjectClass.def("getPlanetDigComponentFromName", &getPlanetDigComponentFromName);
        gameObjectControllerClass.def("castPlanetDigComponent", &GameObjectController::cast<PlanetDigComponent>);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "PlanetDigComponent getPlanetDigComponent()", "Gets the PlanetDigComponent from this game object.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "PlanetDigComponent getPlanetDigComponentFromName(String name)", "Gets the PlanetDigComponent by its name.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "PlanetDigComponent castPlanetDigComponent(PlanetDigComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

    bool PlanetDigComponent::canStaticAddComponent(GameObject* gameObject)
    {
        // Only on a planet, once
        auto planetTerraCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<PlanetTerraComponent>());
        auto planetDigCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<PlanetDigComponent>());
        return nullptr != planetTerraCompPtr && nullptr == planetDigCompPtr;
    }

} // namespace NOWA
