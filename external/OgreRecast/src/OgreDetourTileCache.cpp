/*
    OgreCrowd
    ---------

    Copyright (c) 2012 Jonas Hauquier

    Additional contributions by:

    - mkultra333
    - Paul Wilson

    Sincere thanks and to:

    - Mikko Mononen (developer of Recast navigation libraries)

    Permission is hereby granted, free of charge, to any person obtaining a copy
    of this software and associated documentation files (the "Software"), to deal
    in the Software without restriction, including without limitation the rights
    to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
    copies of the Software, and to permit persons to whom the Software is
    furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
    OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
    THE SOFTWARE.

*/

#include "OgreDetourTileCache.h"
#include "DetourTileCache/DetourTileCache.h"
#include "Detour/DetourNavMesh.h"
#include "Detour/DetourNavMeshQuery.h"
#include <float.h>
#include <cmath>
#include <vector>


///// Static config parameters //////

// Max number of layers a tile can have
// Attention: In a 2.5D level platforms are stacked on top of each other, so one tile column easily has 8 and more layers.
// With 4 the tile cache budget (tw * th * 4) was used up by the first tiles, all further layers were dropped silently
// and the right part of the level had no navmesh at all. So reserve the maximum a tile can deliver.
const int OgreDetourTileCache::EXPECTED_LAYERS_PER_TILE = MAX_LAYERS;

// Max number of (temp) obstacles that can be added to the tilecache
const int OgreDetourTileCache::MAX_OBSTACLES = 128;

// Extra padding added to the border size of tiles (together with agent radius)
const float OgreDetourTileCache::BORDER_PADDING = 3;

// Set to false to disable debug drawing. Improves performance.
bool OgreDetourTileCache::DEBUG_DRAW = true;

/////////////////////////////////////

OgreDetourTileCache::OgreDetourTileCache(OgreRecast* recast, int tileSize)
    : m_recast(recast),
    m_tileSize(tileSize - (tileSize % 8)),  // Make sure tilesize is a multiple of 8
    m_keepInterResults(false),
    m_tileCache(0),
    m_cacheBuildTimeMs(0),
    m_cacheCompressedSize(0),
    m_cacheRawSize(0),
    m_cacheLayerCount(0),
    m_cacheBuildMemUsage(0),
    m_maxTiles(0),
    m_maxPolysPerTile(0),
    m_cellSize(0),
    m_tcomp(0),
    m_geom(0),
    m_th(0),
    m_tw(0),
    mChangedConvexVolumesCount(0),
    mDebugRebuiltBB(0),
    mloadedFromDisk(false),
    m_needsRedraw(false),
    m_isDrawing(false),
    m_obstaclesWereUpdating(false),
    m_pendingObstacles(false),
    m_pendingObstaclesTimer(0.0f),
    m_drawAlloc(new LinearAllocator(256 * 1024))
{
    // Sanity check on tilesize
    if (m_tileSize < 16 || m_tileSize > 128)
        m_tileSize = 48;

    // Attention: The linear allocators must grow with the tile size. 32000 bytes were only enough for 48x48 cells,
    // with bigger tiles (needed for long jump links) buildNavMeshTile failed silently and the tile was missing.
    m_talloc = new LinearAllocator(dtMax(32000, m_tileSize * m_tileSize * 32));
    m_drawAlloc->resize(dtMax(256 * 1024, m_tileSize * m_tileSize * 32));
    m_tcomp = new FastLZCompressor;
    m_tmproc = new MeshProcess;

    m_geom = new InputGeom();
    if (nullptr != m_tmproc)
        m_tmproc->init(m_geom);
}

OgreDetourTileCache::~OgreDetourTileCache()
{
    delete m_drawAlloc;
    m_drawAlloc = nullptr;
    //    dtFreeNavMesh(m_navMesh);
    //    m_navMesh = 0;
    dtFreeTileCache(m_tileCache);
}

bool OgreDetourTileCache::configure(InputGeom* inputGeom)
{
    m_geom = inputGeom;

    // Reuse OgreRecast context for tiled navmesh building
    m_ctx = m_recast->m_ctx;

    if (!m_geom || m_geom->isEmpty())
    {
        m_recast->m_pLog->logMessage("ERROR: OgreDetourTileCache::configure: No vertices and triangles.");
        return false;
    }

    if (!m_geom->getChunkyMesh())
    {
        m_recast->m_pLog->logMessage("ERROR: OgreDetourTileCache::configure: Input mesh has no chunkyTriMesh built.");
        return false;
    }

    m_tmproc->init(m_geom);


    // Init cache bounding box
    const float* bmin = m_geom->getMeshBoundsMin();
    const float* bmax = m_geom->getMeshBoundsMax();

    // Navmesh generation params.
    // Use config from recast module
    m_cfg = m_recast->m_cfg;

    // Most params are taken from OgreRecast::configure, except for these:
    m_cfg.tileSize = m_tileSize;
    m_cfg.borderSize = (int)(m_cfg.walkableRadius + BORDER_PADDING); // Reserve enough padding.
    m_cfg.width = m_cfg.tileSize + m_cfg.borderSize * 2;
    m_cfg.height = m_cfg.tileSize + m_cfg.borderSize * 2;

    // Set mesh bounds
    rcVcopy(m_cfg.bmin, bmin);
    rcVcopy(m_cfg.bmax, bmax);
    // Also define navmesh bounds in recast component
    rcVcopy(m_recast->m_cfg.bmin, bmin);
    rcVcopy(m_recast->m_cfg.bmax, bmax);

    // Cell size navmesh generation property is copied from OgreRecast config
    m_cellSize = m_cfg.cs;

    // Determine grid size (number of tiles) based on bounding box and grid cell size
    int gw = 0, gh = 0;
    rcCalcGridSize(bmin, bmax, m_cellSize, &gw, &gh);   // Calculates total size of voxel grid
    const int ts = m_tileSize;
    const int tw = (gw + ts - 1) / ts;    // Tile width
    const int th = (gh + ts - 1) / ts;    // Tile height
    m_tw = tw;
    m_th = th;
    Ogre::LogManager::getSingletonPtr()->logMessage("Total Voxels: " + Ogre::StringConverter::toString(gw) + " x " + Ogre::StringConverter::toString(gh));
    Ogre::LogManager::getSingletonPtr()->logMessage("Tilesize: " + Ogre::StringConverter::toString(m_tileSize) + "  Cellsize: " + Ogre::StringConverter::toString(m_cellSize));
    Ogre::LogManager::getSingletonPtr()->logMessage("Tiles: " + Ogre::StringConverter::toString(m_tw) + " x " + Ogre::StringConverter::toString(m_th));


    // Max tiles and max polys affect how the tile IDs are caculated.
    // There are 22 bits available for identifying a tile and a polygon.
    int tileBits = rcMin((int)dtIlog2(dtNextPow2(tw * th * EXPECTED_LAYERS_PER_TILE)), 14);
    if (tileBits > 14) tileBits = 14;
    int polyBits = 22 - tileBits;
    m_maxTiles = 1 << tileBits;
    m_maxPolysPerTile = 1 << polyBits;
    Ogre::LogManager::getSingletonPtr()->logMessage("Max Tiles: " + Ogre::StringConverter::toString(m_maxTiles));
    Ogre::LogManager::getSingletonPtr()->logMessage("Max Polys: " + Ogre::StringConverter::toString(m_maxPolysPerTile));


    // Tile cache params.
    memset(&m_tcparams, 0, sizeof(m_tcparams));
    rcVcopy(m_tcparams.orig, bmin);
    m_tcparams.width = m_tileSize;
    m_tcparams.height = m_tileSize;
    // Never more tile cache tiles than the navmesh can take (tileBits are clamped to 14).
    m_tcparams.maxTiles = rcMin(tw * th * EXPECTED_LAYERS_PER_TILE, m_maxTiles);
    m_tcparams.maxObstacles = MAX_OBSTACLES;    // Max number of temp obstacles that can be added to or removed from navmesh

    // Copy the rest of the parameters from OgreRecast config
    m_tcparams.cs = m_cfg.cs;
    m_tcparams.ch = m_cfg.ch;
    // Attention: rcConfig stores these in cells, dtTileCacheParams expects world units (Detour connects neighbour polygons whose height
    // difference is up to 2 * walkableClimb). With cells a climb of 0.4 became 4 world units, so ground and block tops up to 8 units
    // apart were connected and paths led straight through the blocks.
    m_tcparams.walkableHeight = static_cast<float>(m_cfg.walkableHeight) * m_cfg.ch;
    m_tcparams.walkableRadius = static_cast<float>(m_cfg.walkableRadius) * m_cfg.cs;
    m_tcparams.walkableClimb = static_cast<float>(m_cfg.walkableClimb) * m_cfg.ch;
    m_tcparams.maxSimplificationError = m_cfg.maxSimplificationError;

    return initTileCache();
}


bool OgreDetourTileCache::initTileCache()
{
    // BUILD TileCache
    dtFreeTileCache(m_tileCache);

    dtStatus status;

    m_tileCache = dtAllocTileCache();
    if (!m_tileCache)
    {
        m_recast->m_pLog->logMessage("ERROR: buildTiledNavigation: Could not allocate tile cache.");
        return false;
    }
    status = m_tileCache->init(&m_tcparams, m_talloc, m_tcomp, m_tmproc);
    if (dtStatusFailed(status))
    {
        m_recast->m_pLog->logMessage("ERROR: buildTiledNavigation: Could not init tile cache.");
        return false;
    }

    dtFreeNavMesh(m_recast->m_navMesh);

    m_recast->m_navMesh = dtAllocNavMesh();
    if (!m_recast->m_navMesh)
    {
        m_recast->m_pLog->logMessage("ERROR: buildTiledNavigation: Could not allocate navmesh.");
        return false;
    }


    // Init multi-tile navmesh parameters
    dtNavMeshParams params;
    memset(&params, 0, sizeof(params));
    rcVcopy(params.orig, m_tcparams.orig);   // Set world-space origin of tile grid
    params.tileWidth = m_tileSize * m_tcparams.cs;
    params.tileHeight = m_tileSize * m_tcparams.cs;
    params.maxTiles = m_maxTiles;
    params.maxPolys = m_maxPolysPerTile;

    status = m_recast->m_navMesh->init(&params);
    if (dtStatusFailed(status))
    {
        m_recast->m_pLog->logMessage("ERROR: buildTiledNavigation: Could not init navmesh.");
        return false;
    }

    // Init recast navmeshquery with created navmesh (in OgreRecast component)
    m_recast->m_navQuery = dtAllocNavMeshQuery();
    status = m_recast->m_navQuery->init(m_recast->m_navMesh, NAV_QUERY_MAX_NODES);
    if (dtStatusFailed(status))
    {
        m_recast->m_pLog->logMessage("ERROR: buildTiledNavigation: Could not init Detour navmesh query");
        return false;
    }

    return true;
}

void OgreDetourTileCache::forceFinishPendingObstacles()
{
    if (!m_tileCache || !m_recast->m_navMesh)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
            "[DIAG][OgreDetourTileCache] forceFinishPendingObstacles: EARLY OUT, m_tileCache or m_navMesh null.");
        return;
    }

    bool upToDate = false;
    const int maxIterations = 64;
    int iterations = 0;
    while (false == upToDate && iterations < maxIterations)
    {
        std::unique_lock<std::shared_mutex> writeLock(m_recast->m_navMeshMutex);
        m_tileCache->update(0.0f, m_recast->m_navMesh, &upToDate);
        ++iterations;
    }

    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
        "[DIAG][OgreDetourTileCache] forceFinishPendingObstacles: finished after "
        + Ogre::StringConverter::toString(iterations) + " iterations, upToDate=" + Ogre::StringConverter::toString(upToDate));

    if (false == upToDate)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
            "[OgreDetourTileCache] forceFinishPendingObstacles: tile cache did not "
            "reach upToDate state within " + Ogre::StringConverter::toString(maxIterations) +
            " iterations - navmesh may still be stale.");
    }
    else
    {
        m_obstaclesWereUpdating = false;
        m_pendingObstacles = false;
        m_pendingObstaclesTimer = 0.0f;
    }
}

bool OgreDetourTileCache::TileCacheBuild(const std::vector<Ogre::v1::Entity*>& srcMeshes, const std::vector<Ogre::Item*>& srcItems)
{
    InputGeom* inputGeom = new InputGeom(srcMeshes, srcItems);
    return TileCacheBuild(inputGeom);
}

bool OgreDetourTileCache::TileCacheBuild(const std::vector<InputGeom::TerraData>& terraDataList, const std::vector<Ogre::v1::Entity*>& srcMeshes, const std::vector<Ogre::Item*>& srcItems)
{
    InputGeom* inputGeom = new InputGeom(terraDataList, srcMeshes, srcItems);
    return TileCacheBuild(inputGeom);
}

bool OgreDetourTileCache::TileCacheBuild(InputGeom* inputGeom)
{
    mloadedFromDisk = false;
    // Init configuration for specified geometry
    configure(inputGeom);

    dtStatus status;

    // Preprocess tiles.
    // Prepares navmesh tiles in a 2D intermediary format that allows quick conversion to a 3D navmesh

//    ctx->resetTimers();

    m_cacheLayerCount = 0;
    m_cacheCompressedSize = 0;
    m_cacheRawSize = 0;

    for (int y = 0; y < m_th; ++y)
    {
        for (int x = 0; x < m_tw; ++x)
        {
            TileCacheData tiles[MAX_LAYERS];
            memset(tiles, 0, sizeof(tiles));
            int ntiles = rasterizeTileLayers(m_geom, x, y, m_cfg, tiles, MAX_LAYERS);  // This is where the tile is built

            for (int i = 0; i < ntiles; ++i)
            {
                TileCacheData* tile = &tiles[i];
                status = m_tileCache->addTile(tile->data, tile->dataSize, DT_COMPRESSEDTILE_FREE_DATA, 0);  // Add compressed tiles to tileCache
                if (dtStatusFailed(status))
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage("[OgreDetourTileCache] ERROR: Could not add tile layer " + Ogre::StringConverter::toString(i) + " of tile "
                        + Ogre::StringConverter::toString(x) + " x " + Ogre::StringConverter::toString(y) + " (layers so far: " + Ogre::StringConverter::toString(m_cacheLayerCount)
                        + ", max tiles: " + Ogre::StringConverter::toString(m_tcparams.maxTiles) + "). This part of the level will have no navmesh!", Ogre::LML_CRITICAL);
                    dtFree(tile->data);
                    tile->data = 0;
                    continue;
                }

                m_cacheLayerCount++;
                m_cacheCompressedSize += tile->dataSize;
                m_cacheRawSize += calcLayerBufferSize(m_tcparams.width, m_tcparams.height);
            }
        }
    }

    // Build initial meshes
    // Builds detour compatible navmesh from all tiles.
    // A tile will have to be rebuilt if something changes, eg. a temporary obstacle is placed on it.
//    ctx->startTimer(RC_TIMER_TOTAL);
    for (int y = 0; y < m_th; ++y)
        for (int x = 0; x < m_tw; ++x)
            m_tileCache->buildNavMeshTilesAt(x, y, m_recast->m_navMesh); // This immediately builds the tile, without the need of a dtTileCache::update()
    //    ctx->stopTimer(RC_TIMER_TOTAL);

    //    m_cacheBuildTimeMs = ctx->getAccumulatedTime(RC_TIMER_TOTAL)/1000.0f;
    m_cacheBuildMemUsage = m_talloc->high;


    // Count the total size of all generated tiles of the tiled navmesh
    const dtNavMesh* nav = m_recast->m_navMesh;
    if (nullptr == nav)
    {
        return false;
    }

    int navmeshMemUsage = 0;
    for (int i = 0; i < nav->getMaxTiles(); ++i)
    {
        const dtMeshTile* tile = nav->getTile(i);
        if (tile->header)
            navmeshMemUsage += tile->dataSize;
    }

    //    printf("navmeshMemUsage = %.1f kB\n", navmeshMemUsage/1024.0f);
    Ogre::LogManager::getSingletonPtr()->logMessage("Navmesh Mem Usage = " + Ogre::StringConverter::toString(navmeshMemUsage / 1024.0f) + " kB");
    Ogre::LogManager::getSingletonPtr()->logMessage("Tilecache Mem Usage = " + Ogre::StringConverter::toString(m_cacheCompressedSize / 1024.0f) + " kB");


    return true;
}


bool OgreDetourTileCache::buildTile(const int tx, const int ty, InputGeom* inputGeom)
{
    if (!isWithinBounds(tx, ty))
        return false;

    TileCacheData tiles[MAX_LAYERS];
    memset(tiles, 0, sizeof(tiles));
    int ntiles = rasterizeTileLayers(inputGeom, tx, ty, m_cfg, tiles, MAX_LAYERS);

    dtStatus status;
    for (int i = 0; i < ntiles; ++i)
    {
        TileCacheData* tile = &tiles[i];
        dtTileCacheLayerHeader* header = (dtTileCacheLayerHeader*)tile->data;
        removeTile(m_tileCache->getTileRef(m_tileCache->getTileAt(header->tx, header->ty, header->tlayer)));
        status = m_tileCache->addTile(tile->data, tile->dataSize, DT_COMPRESSEDTILE_FREE_DATA, nullptr);

        if (dtStatusFailed(status))
        {
            dtFree(tile->data);
            tile->data = nullptr;
            continue;
        }
    }

    m_tileCache->buildNavMeshTilesAt(tx, ty, m_recast->m_navMesh);

    // Signal full redraw — per-tile ManualObjects are gone.
    // OgreRecastModule::update() picks this up and enqueues a render-thread redraw.
    if (m_isDrawing)
    {
        m_needsRedraw = true;
        m_obstaclesWereUpdating = true;
    }

    return true;
}


int OgreDetourTileCache::rasterizeTileLayers(InputGeom* geom, const int tx, const int ty, const rcConfig& cfg, TileCacheData* tiles, const int maxTiles)
{
    if (!geom || geom->isEmpty())
    {
        m_recast->m_pLog->logMessage("ERROR: buildTile: Input mesh is not specified.");
        return 0;
    }

    if (!geom->getChunkyMesh())
    {
        m_recast->m_pLog->logMessage("ERROR: buildTile: Input mesh has no chunkyTriMesh built.");
        return 0;
    }

    //TODO make these member variables?
    FastLZCompressor comp;
    RasterizationContext rc;

    const float* verts = geom->getVerts();
    const int nverts = geom->getVertCount();

    // The chunky tri mesh in the inputgeom is a simple spatial subdivision structure that allows to
    // process the vertices in the geometry relevant to this part of the tile.
    // The chunky tri mesh is a grid of axis aligned boxes that store indices to the vertices in verts
    // that are positioned in that box.
    const rcChunkyTriMesh* chunkyMesh = geom->getChunkyMesh();

    // Tile bounds.
    const float tcs = m_tileSize * m_cellSize;

    rcConfig tcfg;
    memcpy(&tcfg, &m_cfg, sizeof(tcfg));

    tcfg.bmin[0] = m_cfg.bmin[0] + tx * tcs;
    tcfg.bmin[1] = m_cfg.bmin[1];
    tcfg.bmin[2] = m_cfg.bmin[2] + ty * tcs;
    tcfg.bmax[0] = m_cfg.bmin[0] + (tx + 1) * tcs;
    tcfg.bmax[1] = m_cfg.bmax[1];
    tcfg.bmax[2] = m_cfg.bmin[2] + (ty + 1) * tcs;
    tcfg.bmin[0] -= tcfg.borderSize * tcfg.cs;
    tcfg.bmin[2] -= tcfg.borderSize * tcfg.cs;
    tcfg.bmax[0] += tcfg.borderSize * tcfg.cs;
    tcfg.bmax[2] += tcfg.borderSize * tcfg.cs;


    // This is part of the regular recast navmesh generation pipeline as in OgreRecast::NavMeshBuild()
    // but only up till step 4 and slightly modified.


    // Allocate voxel heightfield where we rasterize our input data to.
    rc.solid = rcAllocHeightfield();
    if (!rc.solid)
    {
        m_recast->m_pLog->logMessage("ERROR: buildNavigation: Out of memory 'solid'.");
        return 0;
    }
    if (!rcCreateHeightfield(m_ctx, *rc.solid, tcfg.width, tcfg.height, tcfg.bmin, tcfg.bmax, tcfg.cs, tcfg.ch))
    {
        m_recast->m_pLog->logMessage("ERROR: buildNavigation: Could not create solid heightfield.");
        return 0;
    }

    // Allocate array that can hold triangle flags.
    // If you have multiple meshes you need to process, allocate
    // an array which can hold the max number of triangles you need to process.
    rc.triareas = new unsigned char[chunkyMesh->maxTrisPerChunk];
    if (!rc.triareas)
    {
        m_recast->m_pLog->logMessage("ERROR: buildNavigation: Out of memory 'm_triareas' (" + Ogre::StringConverter::toString(chunkyMesh->maxTrisPerChunk) + ").");
        return 0;
    }

    float tbmin[2], tbmax[2];
    tbmin[0] = tcfg.bmin[0];
    tbmin[1] = tcfg.bmin[2];
    tbmax[0] = tcfg.bmax[0];
    tbmax[1] = tcfg.bmax[2];
    int cid[512];// TODO: Make grow when returning too many items.
    const int ncid = rcGetChunksOverlappingRect(chunkyMesh, tbmin, tbmax, cid, 512);
    if (!ncid)
    {
        return 0; // empty
    }

    for (int i = 0; i < ncid; ++i)
    {
        const rcChunkyTriMeshNode& node = chunkyMesh->nodes[cid[i]];
        const int* tris = &chunkyMesh->tris[node.i * 3];
        const int ntris = node.n;

        memset(rc.triareas, 0, ntris * sizeof(unsigned char));
        rcMarkWalkableTriangles(m_ctx, tcfg.walkableSlopeAngle,
            verts, nverts, tris, ntris, rc.triareas);

        rcRasterizeTriangles(m_ctx, verts, nverts, tris, rc.triareas, ntris, *rc.solid, tcfg.walkableClimb);
    }

    // Once all geometry is rasterized, we do initial pass of filtering to
    // remove unwanted overhangs caused by the conservative rasterization
    // as well as filter spans where the character cannot possibly stand.
    rcFilterLowHangingWalkableObstacles(m_ctx, tcfg.walkableClimb, *rc.solid);
    rcFilterLedgeSpans(m_ctx, tcfg.walkableHeight, tcfg.walkableClimb, *rc.solid);
    rcFilterWalkableLowHeightSpans(m_ctx, tcfg.walkableHeight, *rc.solid);


    rc.chf = rcAllocCompactHeightfield();
    if (!rc.chf)
    {
        m_recast->m_pLog->logMessage("ERROR: buildNavigation: Out of memory 'chf'.");
        return 0;
    }
    if (!rcBuildCompactHeightfield(m_ctx, tcfg.walkableHeight, tcfg.walkableClimb, *rc.solid, *rc.chf))
    {
        m_recast->m_pLog->logMessage("ERROR: buildNavigation: Could not build compact data.");
        return 0;
    }

    // Erode the walkable area by agent radius.
    if (!rcErodeWalkableArea(m_ctx, tcfg.walkableRadius, *rc.chf))
    {
        m_recast->m_pLog->logMessage("ERROR: buildNavigation: Could not erode.");
        return 0;
    }

    // Mark areas of dynamically added convex polygons
    const ConvexVolume* const* vols = geom->getConvexVolumes();
    for (int i = 0; i < geom->getConvexVolumeCount(); ++i)
    {
        rcMarkConvexPolyArea(m_ctx, vols[i]->verts, vols[i]->nverts,
            vols[i]->hmin, vols[i]->hmax,
            (unsigned char)vols[i]->area, *rc.chf);
    }



    // Up till this part was more or less the same as OgreRecast::NavMeshBuild()
    // The following part is specific for creating a 2D intermediary navmesh tile.

    rc.lset = rcAllocHeightfieldLayerSet();
    if (!rc.lset)
    {
        m_recast->m_pLog->logMessage("ERROR: buildNavigation: Out of memory 'lset'.");
        return 0;
    }
    if (!rcBuildHeightfieldLayers(m_ctx, *rc.chf, tcfg.borderSize, tcfg.walkableHeight, *rc.lset))
    {
        m_recast->m_pLog->logMessage("ERROR: buildNavigation: Could not build heightfield layers.");
        return 0;
    }

    rc.ntiles = 0;
    for (int i = 0; i < rcMin(rc.lset->nlayers, MAX_LAYERS); ++i)
    {
        TileCacheData* tile = &rc.tiles[rc.ntiles++];
        const rcHeightfieldLayer* layer = &rc.lset->layers[i];

        // Store header
        dtTileCacheLayerHeader header;
        header.magic = DT_TILECACHE_MAGIC;
        header.version = DT_TILECACHE_VERSION;

        // Tile layer location in the navmesh.
        header.tx = tx;
        header.ty = ty;
        header.tlayer = i;
        dtVcopy(header.bmin, layer->bmin);
        dtVcopy(header.bmax, layer->bmax);

        // Tile info.
        header.width = (unsigned char)layer->width;
        header.height = (unsigned char)layer->height;
        header.minx = (unsigned char)layer->minx;
        header.maxx = (unsigned char)layer->maxx;
        header.miny = (unsigned char)layer->miny;
        header.maxy = (unsigned char)layer->maxy;
        header.hmin = (unsigned short)layer->hmin;
        header.hmax = (unsigned short)layer->hmax;

        dtStatus status = dtBuildTileCacheLayer(&comp, &header, layer->heights, layer->areas, layer->cons,
            &tile->data, &tile->dataSize);
        if (dtStatusFailed(status))
        {
            return 0;
        }
    }

    // Transfer ownsership of tile data from build context to the caller.
    int n = 0;
    for (int i = 0; i < rcMin(rc.ntiles, maxTiles); ++i)
    {
        tiles[n++] = rc.tiles[i];
        rc.tiles[i].data = 0;
        rc.tiles[i].dataSize = 0;
    }

    return n;
}

void OgreDetourTileCache::handleUpdate(float dt)
{
    if (!m_tileCache || !m_recast->m_navMesh)
        return;

    bool upToDate = false;
    {
        std::unique_lock<std::shared_mutex> writeLock(m_recast->m_navMeshMutex);
        m_tileCache->update(dt, m_recast->m_navMesh, &upToDate);
    }

    if (m_obstaclesWereUpdating)
    {
        if (upToDate)
        {
            m_obstaclesWereUpdating = false;
            m_pendingObstacles = false;
            m_pendingObstaclesTimer = 0.0f;
            // m_needsRedraw remains true so the visual overlay is refreshed
            // on the render thread in OgreRecastModule::update().
        }
        // No timeout fallback: if upToDate stays false it means detour still
        // has pending work; we simply wait another frame.
    }
    else
    {
        m_pendingObstaclesTimer = 0.0f;
    }
}

void OgreDetourTileCache::getTileAtPos(const float* pos, int& tx, int& ty)
{
    //    if (!m_geom) return;
    // TODO is it correct to read from OgreRecast cfg here?
    const float* bmin = m_recast->m_cfg.bmin;

    const float ts = getTileSize();
    tx = (int)((pos[0] - bmin[0]) / ts);
    ty = (int)((pos[2] - bmin[2]) / ts);
}

Ogre::Vector2 OgreDetourTileCache::getTileAtPos(const Ogre::Vector3 pos)
{
    float position[3];
    OgreRecast::OgreVect3ToFloatA(pos, position);
    int tx; int ty;

    getTileAtPos(position, tx, ty);

    return Ogre::Vector2(tx, ty);
}

bool OgreDetourTileCache::tileExists(int tx, int ty)
{
    if (!isWithinBounds(tx, ty))
        return false;

    dtCompressedTileRef tiles;
    int nTiles = m_tileCache->getTilesAt(tx, ty, &tiles, 1);

    // Return wheter a tile exists on some layer at grid position (tx,ty)
    return nTiles > 0;
}

bool OgreDetourTileCache::isWithinBounds(int tx, int ty)
{
    if (tx < 0 || tx >= m_tw)
        return false;

    if (ty < 0 || ty >= m_th)
        return false;

    return true;
}

bool OgreDetourTileCache::isWithinBounds(Ogre::Vector3 pos)
{
    Ogre::Vector2 tpos = getTileAtPos(pos);
    return isWithinBounds((int)tpos.x, (int)tpos.y);
}

TileSelection OgreDetourTileCache::getBounds()
{
    TileSelection result;

    result.minTx = 0;
    result.minTy = 0;
    result.maxTx = m_tw - 1;    // TODO off by one?
    result.maxTy = m_th - 1;

    result.bounds = getWorldSpaceBounds();

    return result;
}

Ogre::AxisAlignedBox OgreDetourTileCache::getWorldSpaceBounds()
{
    Ogre::AxisAlignedBox result;
    result.setMinimum(m_cfg.bmin[0], m_cfg.bmin[1], m_cfg.bmin[2]);
    result.setMaximum(m_cfg.bmax[0], m_cfg.bmax[1], m_cfg.bmax[2]);

    return result;
}

void OgreDetourTileCache::clearAllTempObstacles()
{
    if (!m_tileCache)
        return;
    for (int i = 0; i < m_tileCache->getObstacleCount(); ++i)
    {
        const dtTileCacheObstacle* ob = m_tileCache->getObstacle(i);
        if (ob->state == DT_OBSTACLE_EMPTY) continue;
        m_tileCache->removeObstacle(m_tileCache->getObstacleRef(ob));
    }
}

// TODO it's also possible, like with convex obstacles, to draw the changed navmesh (as cylindrical obstacles also involve re-rasterizing the navmesh tiles)
dtObstacleRef OgreDetourTileCache::addTempObstacle(Ogre::Vector3 pos)
{
    if (!m_tileCache)
        return 0;

    float p[3];
    OgreRecast::OgreVect3ToFloatA(pos, p);
    p[1] -= 0.5f;
    dtObstacleRef result;
    dtObstacleRef rval = m_tileCache->addObstacle(p, TEMP_OBSTACLE_RADIUS, TEMP_OBSTACLE_HEIGHT, &result);
    if (rval != DT_SUCCESS)
        return 0;

    return result;
}

dtObstacleRef OgreDetourTileCache::removeTempObstacle(Ogre::Vector3 raySource, Ogre::Vector3 rayHit)
{
    if (!m_tileCache)
        return 0;

    float sp[3]; float sq[3];
    OgreRecast::OgreVect3ToFloatA(raySource, sp);
    OgreRecast::OgreVect3ToFloatA(rayHit, sq);

    dtObstacleRef ref = hitTestObstacle(m_tileCache, sp, sq);
    m_tileCache->removeObstacle(ref);

    return ref;
}

bool OgreDetourTileCache::removeTempObstacle(dtObstacleRef obstacleRef)
{
    if (m_tileCache->removeObstacle(obstacleRef) == DT_SUCCESS)
        return true;
    else
        return false;
}


static bool isectSegAABB(const float* sp, const float* sq,
    const float* amin, const float* amax,
    float& tmin, float& tmax)
{
    static const float EPS = 1e-6f;

    float d[3];
    rcVsub(d, sq, sp);
    tmin = 0;  // set to -FLT_MAX to get first hit on line
    tmax = FLT_MAX;		// set to max distance ray can travel (for segment)

    // For all three slabs
    for (int i = 0; i < 3; i++)
    {
        if (fabsf(d[i]) < EPS)
        {
            // Ray is parallel to slab. No hit if origin not within slab
            if (sp[i] < amin[i] || sp[i] > amax[i])
                return false;
        }
        else
        {
            // Compute intersection t value of ray with near and far plane of slab
            const float ood = 1.0f / d[i];
            float t1 = (amin[i] - sp[i]) * ood;
            float t2 = (amax[i] - sp[i]) * ood;
            // Make t1 be intersection with near plane, t2 with far plane
            if (t1 > t2) rcSwap(t1, t2);
            // Compute the intersection of slab intersections intervals
            if (t1 > tmin) tmin = t1;
            if (t2 < tmax) tmax = t2;
            // Exit with no collision as soon as slab intersection becomes empty
            if (tmin > tmax) return false;
        }
    }

    return true;
}

dtObstacleRef OgreDetourTileCache::hitTestObstacle(const dtTileCache* tc, const float* sp, const float* sq)
{
    float tmin = FLT_MAX;
    const dtTileCacheObstacle* obmin = 0;
    for (int i = 0; i < tc->getObstacleCount(); ++i)
    {
        const dtTileCacheObstacle* ob = tc->getObstacle(i);
        if (ob->state == DT_OBSTACLE_EMPTY)
            continue;

        float bmin[3], bmax[3], t0, t1;
        tc->getObstacleBounds(ob, bmin, bmax);

        if (isectSegAABB(sp, sq, bmin, bmax, t0, t1))
        {
            if (t0 < tmin)
            {
                tmin = t0;
                obmin = ob;
            }
        }
    }
    return tc->getObstacleRef(obmin);
}


// TODO unused??
void drawObstacles(const dtTileCache* tc)
{
    // Draw obstacles
    for (int i = 0; i < tc->getObstacleCount(); ++i)
    {
        const dtTileCacheObstacle* ob = tc->getObstacle(i);
        if (ob->state == DT_OBSTACLE_EMPTY) continue;
        float bmin[3], bmax[3];
        tc->getObstacleBounds(ob, bmin, bmax);

        unsigned int col = 0;
        /*
                        if (ob->state == DT_OBSTACLE_PROCESSING)
                                col = duRGBA(255,255,0,128);
                        else if (ob->state == DT_OBSTACLE_PROCESSED)
                                col = duRGBA(255,192,0,192);
                        else if (ob->state == DT_OBSTACLE_REMOVING)
                                col = duRGBA(220,0,0,128);
        */
        // TODO draw in Ogre scene
        //		duDebugDrawCylinder(dd, bmin[0],bmin[1],bmin[2], bmax[0],bmax[1],bmax[2], col);
        //		duDebugDrawCylinderWire(dd, bmin[0],bmin[1],bmin[2], bmax[0],bmax[1],bmax[2], duDarkenCol(col), 2);
    }
}

void OgreDetourTileCache::drawNavMesh(bool draw)
{
    m_isDrawing = draw;

    if (false == draw)
    {
        m_recast->destroyNavMesh();
        return;
    }

    if (!DEBUG_DRAW)
        return;

    // Destroy old visual and start fresh accumulation
    m_recast->destroyNavMesh();
    m_recast->beginNavMeshAccum();

    for (int y = 0; y < m_th; ++y)
        for (int x = 0; x < m_tw; ++x)
            drawDetail(x, y, true);

    drawJumpLinks();

    // Single GPU upload for the entire navmesh — one draw call for tris,
    // one draw call for lines. No per-tile ManualObject streaming.
    m_recast->flushNavMesh();
}

bool OgreDetourTileCache::getObstaclesWereUpdating() const
{
    return m_obstaclesWereUpdating;
}

int OgreDetourTileCache::getObstacleCount() const
{
    if (!m_tileCache)
        return 0;
    return m_tileCache->getObstacleCount();
}

const dtTileCacheObstacle* OgreDetourTileCache::getObstacle(int index) const
{
    if (!m_tileCache)
        return nullptr;
    return m_tileCache->getObstacle(index);
}

bool OgreDetourTileCache::isLoadedFromDisk(void) const
{
    return mloadedFromDisk;
}

void OgreDetourTileCache::setInputGeom(InputGeom* geom)
{
    // Always replace — even if m_geom is already set (stale empty placeholder)
    if (nullptr != m_geom)
    {
        delete m_geom;
        m_geom = nullptr;
    }

    m_geom = geom;

    // m_tmproc is shared with the already-initialised tile cache.
    // Updating its internal m_geom here means rasterizeTileLayers() sees
    // real geometry when rebuilding tiles after addConvexShapeObstacle().
    if (nullptr != m_tmproc && nullptr != m_geom)
        m_tmproc->init(m_geom);
}

bool OgreDetourTileCache::hasPendingObstacles() const
{
    return m_pendingObstacles;
}

InputGeom* OgreDetourTileCache::getInputGeom(void) const
{
    return m_geom;
}

bool OgreDetourTileCache::getNeedsRedraw() const
{
    return this->m_needsRedraw;
}

void OgreDetourTileCache::clearNeedsRedraw()
{
    this->m_needsRedraw = false;
}

void OgreDetourTileCache::drawDetail(const int tx, const int ty, bool draw)
{
    if (!DEBUG_DRAW || !draw)
        return;

    dtCompressedTileRef tiles[MAX_LAYERS];
    const int ntiles = m_tileCache->getTilesAt(tx, ty, tiles, MAX_LAYERS);
    if (ntiles == 0)
        return;

    // m_drawAlloc is a member allocated once at construction time.
    // We reuse it across all tiles to avoid thousands of dtAlloc/dtFree
    // calls (one per tile) which caused severe frame rate drops.

    struct TileCacheBuildContext
    {
        explicit TileCacheBuildContext(dtTileCacheAlloc* a)
            : layer(nullptr),
            lcset(nullptr),
            lmesh(nullptr),
            alloc(a)
        {
        }

        ~TileCacheBuildContext()
        {
            purge();
        }

        void purge()
        {
            dtFreeTileCacheLayer(alloc, layer);
            layer = nullptr;
            dtFreeTileCacheContourSet(alloc, lcset);
            lcset = nullptr;
            dtFreeTileCachePolyMesh(alloc, lmesh);
            lmesh = nullptr;
        }

        dtTileCacheLayer* layer;
        dtTileCacheContourSet* lcset;
        dtTileCachePolyMesh* lmesh;
        dtTileCacheAlloc* alloc;
    };

    dtTileCacheCompressor* tcomp = m_tileCache->getCompressor();
    const dtTileCacheParams* params = m_tileCache->getParams();

    for (int i = 0; i < ntiles; ++i)
    {
        const dtCompressedTile* tile = m_tileCache->getTileByRef(tiles[i]);
        if (!tile)
            continue;

        // Reset the reusable allocator for each tile layer.
        // reset() sets top=0 so previously allocated memory is overwritten.
        // This is safe because TileCacheBuildContext::purge() was already called
        // by the previous iteration's destructor, clearing all dtFree references.
        m_drawAlloc->reset();

        TileCacheBuildContext bc(m_drawAlloc);
        const int walkableClimbVx =
            static_cast<int>(params->walkableClimb / params->ch);
        dtStatus status;

        status = dtDecompressTileCacheLayer(
            m_drawAlloc, tcomp, tile->data, tile->dataSize, &bc.layer);
        if (dtStatusFailed(status))
            continue;

        // Replicate active obstacle markings so the debug draw matches what
        // buildNavMeshTile() produces for pathfinding. The compressed tile
        // data stores base geometry only — obstacle cell markings are applied
        // transiently inside dtTileCache::update() and never written back.
        {
            const int nobs = m_tileCache->getObstacleCount();
            for (int oi = 0; oi < nobs; ++oi)
            {
                const dtTileCacheObstacle* ob = m_tileCache->getObstacle(oi);
                if (!ob) continue;
                if (ob->state == DT_OBSTACLE_EMPTY ||
                    ob->state == DT_OBSTACLE_REMOVING)
                    continue;

                if (ob->type == DT_OBSTACLE_BOX)
                {
                    dtMarkBoxArea(*bc.layer, tile->header->bmin,
                        params->cs, params->ch,
                        ob->box.bmin, ob->box.bmax,
                        DT_TILECACHE_NULL_AREA);
                }
                else if (ob->type == DT_OBSTACLE_CYLINDER)
                {
                    dtMarkCylinderArea(*bc.layer, tile->header->bmin,
                        params->cs, params->ch,
                        ob->cylinder.pos,
                        ob->cylinder.radius, ob->cylinder.height,
                        DT_TILECACHE_NULL_AREA);
                }
            }
        }

        status = dtBuildTileCacheRegions(m_drawAlloc, *bc.layer, walkableClimbVx);
        if (dtStatusFailed(status))
            continue;

        bc.lcset = dtAllocTileCacheContourSet(m_drawAlloc);
        if (!bc.lcset)
            continue;

        status = dtBuildTileCacheContours(m_drawAlloc, *bc.layer,
            walkableClimbVx, params->maxSimplificationError, *bc.lcset);
        if (dtStatusFailed(status))
            continue;

        bc.lmesh = dtAllocTileCachePolyMesh(m_drawAlloc);
        if (!bc.lmesh)
            continue;

        status = dtBuildTileCachePolyMesh(m_drawAlloc, *bc.lcset, *bc.lmesh);
        if (dtStatusFailed(status))
            continue;

        // Accumulate tile geometry into OgreRecast's CPU-side buffers.
        // flushNavMesh() performs the single GPU upload after all tiles are done.
        drawPolyMesh("All", *bc.lmesh, tile->header->bmin,
            params->cs, params->ch, *bc.layer, true, true);
    }
}

void OgreDetourTileCache::drawPolyMesh(const Ogre::String tileName, const struct dtTileCachePolyMesh& mesh, const float* orig, const float cs,
    const float ch, const struct dtTileCacheLayer& regionLayers, bool colorRegions, bool draw)
{
    const int nvp = mesh.nvp;

    const unsigned short* verts = mesh.verts;
    const unsigned short* polys = mesh.polys;
    const unsigned char* areas = mesh.areas;
    const unsigned char* regs = regionLayers.regs;
    const int nverts = mesh.nverts;
    const int npolys = mesh.npolys;
    const int maxpolys = m_maxPolysPerTile;

    unsigned short* regions = new unsigned short[npolys];
    for (int i = 0; i < npolys; i++)
    {
        regions[i] = (const unsigned short)regs[i];
    }

    m_recast->CreateRecastPolyMesh(tileName, verts, nverts, polys, npolys, areas, maxpolys, regions, nvp, cs, ch, orig, draw, colorRegions);

    delete[] regions;
}


int OgreDetourTileCache::addConvexShapeObstacle(ConvexVolume* obstacle)
{
    if (nullptr == m_tileCache)
        return -1;

    // Safety: refuse if we are close to dtTileCache's internal MAX_REQUESTS limit.
    // Each addBoxObstacle and removeObstacle counts as one request.
    // Exceeding MAX_REQUESTS corrupts the tile cache and causes GPU TDR.
    int maxObstacles = m_geom->getConvexVolumeCount();
    if (maxObstacles >= MAX_OBSTACLES - 4)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
            "[OgreDetourTileCache] addConvexShapeObstacle: obstacle count near limit, skipping.");
        return -1;
    }

    int result = m_geom->addConvexVolume(obstacle);

    if (result == -1)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
            "[OgreDetourTileCache] addConvexShapeObstacle: MAX_VOLUMES reached.");
        return -1;
    }

    if (mloadedFromDisk)
    {
        // Attention: Use the obstacle's own height range, not the whole navmesh height (m_cfg.bmin[1]/bmax[1]).
        // In a side scroller (Y-up = gravity) a full height box also cut all platforms stacked above or below the obstacle.
        float bmin[3] = { obstacle->bmin[0], obstacle->hmin, obstacle->bmin[2] };
        float bmax[3] = { obstacle->bmax[0], obstacle->hmax, obstacle->bmax[2] };

        obstacle->bmin[1] = bmin[1];
        obstacle->bmax[1] = bmax[1];

        dtObstacleRef ref = 0;
        dtStatus status = m_tileCache->addBoxObstacle(bmin, bmax, &ref);

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
            "[DIAG][OgreDetourTileCache] addConvexShapeObstacle: addBoxObstacle status="
            + Ogre::StringConverter::toString(status) + " ref=" + Ogre::StringConverter::toString(ref)
            + " X=[" + Ogre::StringConverter::toString(bmin[0]) + "," + Ogre::StringConverter::toString(bmax[0]) + "]"
            + " Z=[" + Ogre::StringConverter::toString(bmin[2]) + "," + Ogre::StringConverter::toString(bmax[2]) + "]");

        if (dtStatusFailed(status))
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                "[OgreDetourTileCache] addConvexShapeObstacle: addBoxObstacle failed (status="
                + Ogre::StringConverter::toString(status) + ").");
            return -1;
        }
        mBoxObstacleRefs[obstacle] = ref;

        m_needsRedraw = true;
        m_obstaclesWereUpdating = true;
        m_pendingObstacles = true;
        m_pendingObstaclesTimer = 0.0f;

        this->forceFinishPendingObstacles();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
            "[DIAG][OgreDetourTileCache] addConvexShapeObstacle: after forceFinishPendingObstacles, m_pendingObstacles="
            + Ogre::StringConverter::toString(m_pendingObstacles) + " m_obstaclesWereUpdating=" + Ogre::StringConverter::toString(m_obstaclesWereUpdating));

        return result;
    }

    // Built-from-geometry path — rebuild affected tiles directly
    int ntouched = 0;
    dtCompressedTileRef touched[DT_MAX_TOUCHED_TILES];
    m_tileCache->queryTiles(obstacle->bmin, obstacle->bmax,
        touched, &ntouched, DT_MAX_TOUCHED_TILES);

    for (int i = 0; i < ntouched; ++i)
    {
        const dtCompressedTile* tile = m_tileCache->getTileByRef(touched[i]);
        if (tile)
        {
            int tx = tile->header->tx;
            int ty = tile->header->ty;
            tile = nullptr;
            buildTile(tx, ty, m_geom);
        }
    }

    return result;
}

TileSelection OgreDetourTileCache::getTileSelection(const Ogre::AxisAlignedBox& selectionArea)
{
    // TODO Account for origin? Have a look at dtTileCache::queryTiles()
    TileSelection result;

    // Verify whether area to select falls within tilecache bounds, otherwise clip
    Ogre::Vector3 min = selectionArea.getMinimum();
    if (min.x < m_cfg.bmin[0])
        min.x = m_cfg.bmin[0];
    if (min.z < m_cfg.bmin[2])
        min.z = m_cfg.bmin[2];
    if (min.x > m_cfg.bmax[0])
        min.x = m_cfg.bmax[0];
    if (min.z > m_cfg.bmax[2])
        min.z = m_cfg.bmax[2];

    Ogre::Vector3 max = selectionArea.getMaximum();
    if (max.x < m_cfg.bmin[0])
        max.x = m_cfg.bmin[0];
    if (max.z < m_cfg.bmin[2])
        max.z = m_cfg.bmin[2];
    if (max.x > m_cfg.bmax[0])
        max.x = m_cfg.bmax[0];
    if (max.z > m_cfg.bmax[2])
        max.z = m_cfg.bmax[2];


    // Width of one tile in world units
    float tileWidth = getTileSize();

    // Calculate tile index range that falls within bounding box
    result.minTx = (min.x - m_cfg.bmin[0]) / tileWidth;
    result.maxTx = (max.x - m_cfg.bmin[0]) / tileWidth;
    result.minTy = (min.z - m_cfg.bmin[2]) / tileWidth;
    result.maxTy = (max.z - m_cfg.bmin[2]) / tileWidth;
    // TODO you can also go the other route: using cellsize and tilesize

// Let's assume these will be correct for a small performance gain
/*
    // Assert tx and ty are within index bounds, otherwise clip
    if (result.minTx < 0)
        result.minTx = 0;
    if (result.maxTx < 0)
        result.maxTx = 0;
    if (result.minTx > m_tw)
        result.minTx = m_tw;
    if (result.maxTx > m_tw)
        result.maxTx = m_tw;

    if (result.minTy < 0)
        result.minTy = 0;
    if (result.maxTy < 0)
        result.maxTy = 0;
    if (result.minTy > m_th)
        result.minTy = m_th;
    if (result.maxTy > m_th)
        result.maxTy = m_th;
*/

// Calculate proper bounds aligned to tile bounds
    min.x = m_cfg.bmin[0] + (result.minTx * tileWidth);
    min.y = m_cfg.bmin[1];
    min.z = m_cfg.bmin[2] + (result.minTy * tileWidth);

    max.x = m_cfg.bmin[0] + ((result.maxTx + 1) * tileWidth);
    max.y = m_cfg.bmax[1];
    max.z = m_cfg.bmin[2] + ((result.maxTy + 1) * tileWidth);
    // TODO does this box need to be offset a little further with borders?


        // Return result
    result.bounds.setMinimum(min);
    result.bounds.setMaximum(max);

    return result;
}

Ogre::AxisAlignedBox OgreDetourTileCache::getTileBounds(int tx, int ty)
{
    const float* bmin = m_recast->m_cfg.bmin;
    const float ts = getTileSize();


    Ogre::AxisAlignedBox result;


    result.setMinimum(
        bmin[0] + tx * ts,
        bmin[1],
        bmin[2] + ty * ts
    );

    result.setMaximum(
        bmin[0] + (tx + 1) * ts,
        m_recast->m_cfg.bmax[1],
        bmin[2] + (ty + 1) * ts
    );

    return result;
}

Ogre::AxisAlignedBox OgreDetourTileCache::getTileAlignedBox(const Ogre::AxisAlignedBox& selectionArea)
{
    return getTileSelection(selectionArea).bounds;
}

void OgreDetourTileCache::buildTiles(InputGeom* inputGeom, const Ogre::AxisAlignedBox* areaToUpdate)
{
    // Use bounding box from inputgeom if no area was explicitly specified
    Ogre::AxisAlignedBox updateArea;
    if (!areaToUpdate)
        updateArea = inputGeom->getBoundingBox();
    else
        updateArea = *areaToUpdate;

    // Reduce bounding area a little with one cell in size, to be sure that if it was already tile-aligned, we don't select an extra tile
    updateArea.setMinimum(updateArea.getMinimum() + Ogre::Vector3(m_cellSize, 0, m_cellSize));
    updateArea.setMaximum(updateArea.getMaximum() - Ogre::Vector3(m_cellSize, 0, m_cellSize));

    // Select tiles to build or rebuild (builds a tile-aligned BB)
    TileSelection selection = getTileSelection(updateArea);


    // Debug drawing of bounding area that is updated
    // Remove previous debug drawn bounding box of rebuilt area
    if (mDebugRebuiltBB)
    {
        mDebugRebuiltBB->detachFromParent();
        m_recast->m_pSceneMgr->destroyManualObject(mDebugRebuiltBB);
        mDebugRebuiltBB = NULL;
    }
#if OGRE_RECAST_DEBUG
    mDebugRebuiltBB = InputGeom::drawBoundingBox(selection.bounds, m_recast->m_pSceneMgr);
#endif

    int tilesToBuildX = (selection.maxTx - selection.minTx) + 1;  // Tile ranges are inclusive
    int tilesToBuildY = (selection.maxTy - selection.minTy) + 1;
    if (tilesToBuildX * tilesToBuildY > 5)
        Ogre::LogManager::getSingletonPtr()->logMessage("Building " + Ogre::StringConverter::toString(tilesToBuildX) + " x " + Ogre::StringConverter::toString(tilesToBuildY) + " navmesh tiles.");

    // Build tiles
    for (int ty = selection.minTy; ty <= selection.maxTy; ty++)
    {
        for (int tx = selection.minTx; tx <= selection.maxTx; tx++)
        {
            buildTile(tx, ty, inputGeom);
        }
    }
}

void OgreDetourTileCache::buildTiles(const std::vector<Ogre::v1::Entity*>& srcEntities, const std::vector<Ogre::Item*>& srcItems, const Ogre::AxisAlignedBox* areaToUpdate)
{
    InputGeom geom = InputGeom(srcEntities, srcItems, getTileAlignedBox(*areaToUpdate));
    buildTiles(&geom);
}

void OgreDetourTileCache::unloadTiles(const Ogre::AxisAlignedBox& areaToUpdate)
{
    // Determine which navmesh tiles have to be removed
    float bmin[3], bmax[3];
    OgreRecast::OgreVect3ToFloatA(areaToUpdate.getMinimum(), bmin);
    OgreRecast::OgreVect3ToFloatA(areaToUpdate.getMaximum(), bmax);
    dtCompressedTileRef touched[DT_MAX_TOUCHED_TILES];
    int ntouched = 0;
    m_tileCache->queryTiles(bmin, bmax, touched, &ntouched, DT_MAX_TOUCHED_TILES);

    // Remove tiles
    for (int i = 0; i < ntouched; ++i)
    {
        removeTile(touched[i]);
    }
}

bool OgreDetourTileCache::removeTile(dtCompressedTileRef tileRef)
{
    if (!tileRef)
        return false;

    dtStatus status = m_tileCache->removeTile(tileRef, nullptr, nullptr);
    if (status != DT_SUCCESS)
        return false;

    // Debug redraw is triggered via m_needsRedraw at the end of
    // buildTile() — no per-tile ManualObject to remove anymore.
    if (m_isDrawing)
    {
        m_needsRedraw = true;
    }

    return true;
}

ConvexVolume* OgreDetourTileCache::getConvexShapeObstacle(int obstacleIndex)
{
    return m_geom->getConvexVolume(obstacleIndex);
}

int OgreDetourTileCache::getConvexShapeObstacleId(ConvexVolume* convexHull)
{
    return m_geom->getConvexVolumeId(convexHull);
}

bool OgreDetourTileCache::removeConvexShapeObstacle(ConvexVolume* convexHull)
{
    /*Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
        "[DIAG] removeConvexShapeObstacle convexHull=" + Ogre::StringConverter::toString((size_t)convexHull)
        + " mBoxObstacleRefs.size=" + Ogre::StringConverter::toString(mBoxObstacleRefs.size())
        + " m_geom->getConvexVolumeCount()=" + Ogre::StringConverter::toString(m_geom->getConvexVolumeCount()));*/

        // Check if this was added via the temp obstacle path (loaded-from-disk).
    auto boxIt = mBoxObstacleRefs.find(convexHull);
    if (boxIt != mBoxObstacleRefs.end())
    {
        // Remove from dtTileCache temp obstacle list.
        // Tile rebuild is deferred to next handleUpdate() call.
        dtStatus status = m_tileCache->removeObstacle(boxIt->second);
        mBoxObstacleRefs.erase(boxIt);
        m_pendingObstacles = true;
        m_needsRedraw = true;
        m_obstaclesWereUpdating = true;

        // Also remove from m_geom tracking so index/ray tests stay consistent.
        int id = m_geom->getConvexVolumeId(convexHull);
        if (id != -1)
        {
            ConvexVolume* removed = nullptr;
            m_geom->deleteConvexVolume(id, &removed);
        }

        if (dtStatusFailed(status))
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[OgreDetourTileCache] removeConvexShapeObstacle: removeObstacle failed.");
            return false;
        }
        return true;
    }

    // Standard path: obstacle was added via buildTile (built-from-geometry).
    int id = getConvexShapeObstacleId(convexHull);
    return removeConvexShapeObstacleById(id);
}

bool OgreDetourTileCache::removeConvexShapeObstacleById(int obstacleIndex,
    ConvexVolume** removedVolume)
{
    ConvexVolume* obstacle = nullptr;
    if (!m_geom->deleteConvexVolume(obstacleIndex, &obstacle))
        return false;

    if (removedVolume != nullptr)
        *removedVolume = obstacle;

    // If this was a box obstacle (loaded-from-disk path), remove via temp API.
    auto boxIt = mBoxObstacleRefs.find(obstacle);
    if (boxIt != mBoxObstacleRefs.end())
    {
        m_tileCache->removeObstacle(boxIt->second);
        mBoxObstacleRefs.erase(boxIt);
        m_needsRedraw = true;
        m_obstaclesWereUpdating = true;
        return true;
    }

    // Standard path: rebuild affected tiles without this convex area.
    int ntouched = 0;
    dtCompressedTileRef touched[DT_MAX_TOUCHED_TILES];
    m_tileCache->queryTiles(obstacle->bmin, obstacle->bmax,
        touched, &ntouched, DT_MAX_TOUCHED_TILES);

    for (int i = 0; i < ntouched; ++i)
    {
        const dtCompressedTile* tile = m_tileCache->getTileByRef(touched[i]);
        if (tile)
        {
            int tx = tile->header->tx;
            int ty = tile->header->ty;
            tile = nullptr;
            buildTile(tx, ty, m_geom);
        }
    }

    return true;
}

int OgreDetourTileCache::hitTestConvexShapeObstacle(Ogre::Vector3 raySource, Ogre::Vector3 rayHit)
{
    float sp[3]; float sq[3];
    OgreRecast::OgreVect3ToFloatA(raySource, sp);
    OgreRecast::OgreVect3ToFloatA(rayHit, sq);

    int shapeIdx = m_geom->hitTestConvexVolume(sp, sq);

    return shapeIdx;
}

int OgreDetourTileCache::removeConvexShapeObstacle(Ogre::Vector3 raySource, Ogre::Vector3 rayHit, ConvexVolume** removedVolume)
{
    int shapeIdx = hitTestConvexShapeObstacle(raySource, rayHit);

    if (shapeIdx == -1)
        return -1;

    removeConvexShapeObstacleById(shapeIdx, removedVolume);
    return shapeIdx;
}


std::vector<dtCompressedTileRef> OgreDetourTileCache::getTilesAroundPoint(Ogre::Vector3 point, Ogre::Real radius)
{
    std::vector<dtCompressedTileRef> result;

    // calculate bounds
    float bmin[3]; float bmax[3];
    bmin[0] = point.x - radius;
    bmin[1] = point.y - radius;
    bmin[2] = point.z - radius;
    bmax[0] = point.x + radius;
    bmax[1] = point.y + radius;
    bmax[2] = point.z + radius;

    dtCompressedTileRef results[DT_MAX_TOUCHED_TILES];
    int resultCount = 0;
    m_tileCache->queryTiles(bmin, bmax, results, &resultCount, DT_MAX_TOUCHED_TILES);

    if (resultCount > 0)
        result.assign(results, results + resultCount);

    return result;
}

std::vector<dtCompressedTileRef> OgreDetourTileCache::getTilesContainingBox(Ogre::Vector3 boxMin, Ogre::Vector3 boxMax)
{
    std::vector<dtCompressedTileRef> result;

    // calculate bounds
    float bmin[3]; float bmax[3];
    OgreRecast::OgreVect3ToFloatA(boxMin, bmin);
    OgreRecast::OgreVect3ToFloatA(boxMax, bmax);

    dtCompressedTileRef results[DT_MAX_TOUCHED_TILES];
    int resultCount = 0;
    m_tileCache->queryTiles(bmin, bmax, results, &resultCount, DT_MAX_TOUCHED_TILES);

    if (resultCount > 0)
        result.assign(results, results + resultCount);

    return result;
}

bool OgreDetourTileCache::saveAll(Ogre::String filename)
{
    if (!m_tileCache)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage("Error: OgreDetourTileCache::saveAll(" + filename + "). Could not save tilecache, no tilecache to save.");
        return false;
    }

    FILE* fp = fopen(filename.data(), "wb");
    if (!fp)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage("Error: OgreDetourTileCache::saveAll(" + filename + "). Could not save file.");
        return false;
    }

    // Store header.
    TileCacheSetHeader header;
    header.magic = TILECACHESET_MAGIC;
    header.version = TILECACHESET_VERSION;
    header.numTiles = 0;
    for (int i = 0; i < m_tileCache->getTileCount(); ++i)
    {
        const dtCompressedTile* tile = m_tileCache->getTile(i);
        if (!tile || !tile->header || !tile->dataSize) continue;
        header.numTiles++;
    }
    memcpy(&header.cacheParams, m_tileCache->getParams(), sizeof(dtTileCacheParams));
    memcpy(&header.meshParams, m_recast->m_navMesh->getParams(), sizeof(dtNavMeshParams));
    memcpy(&header.recastConfig, &m_cfg, sizeof(rcConfig));
    fwrite(&header, sizeof(TileCacheSetHeader), 1, fp);

    // Store tiles.
    for (int i = 0; i < m_tileCache->getTileCount(); ++i)
    {
        const dtCompressedTile* tile = m_tileCache->getTile(i);
        if (!tile || !tile->header || !tile->dataSize) continue;

        TileCacheTileHeader tileHeader;
        tileHeader.tileRef = m_tileCache->getTileRef(tile);
        tileHeader.dataSize = tile->dataSize;
        fwrite(&tileHeader, sizeof(tileHeader), 1, fp);

        fwrite(tile->data, tile->dataSize, 1, fp);
    }

    fclose(fp);
    return true;
}

bool OgreDetourTileCache::loadAll(Ogre::String filename)
{
    FILE* fp = fopen(filename.data(), "rb");
    if (!fp)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage("Error: OgreDetourTileCache::loadAll(" + filename + "). Could not open file.");
        return false;
    }

    // Read header.
    TileCacheSetHeader header;
    fread(&header, sizeof(TileCacheSetHeader), 1, fp);
    if (header.magic != TILECACHESET_MAGIC)
    {
        fclose(fp);
        Ogre::LogManager::getSingletonPtr()->logMessage("Error: OgreDetourTileCache::loadAll(" + filename + "). File does not appear to contain valid tilecache data.");
        return false;
    }
    if (header.version != TILECACHESET_VERSION)
    {
        fclose(fp);
        Ogre::LogManager::getSingletonPtr()->logMessage("Error: OgreDetourTileCache::loadAll(" + filename + "). File contains a different version of the tilecache data format (" + Ogre::StringConverter::toString(header.version) + " instead of " + Ogre::StringConverter::toString(TILECACHESET_VERSION) + ").");
        return false;
    }

    m_recast->m_navMesh = dtAllocNavMesh();
    if (!m_recast->m_navMesh)
    {
        fclose(fp);
        Ogre::LogManager::getSingletonPtr()->logMessage("Error: OgreDetourTileCache::loadAll(" + filename + "). Could not allocate navmesh.");
        return false;
    }
    dtStatus status = m_recast->m_navMesh->init(&header.meshParams);
    if (dtStatusFailed(status))
    {
        fclose(fp);
        Ogre::LogManager::getSingletonPtr()->logMessage("Error: OgreDetourTileCache::loadAll(" + filename + "). Could not init navmesh.");
        return false;
    }

    // The tile size of the file may differ from the constructor tile size, so size the allocators for the loaded tiles.
    {
        const int cells = header.cacheParams.width * header.cacheParams.height;
        if (m_talloc->capacity < cells * 32)
            m_talloc->resize(cells * 32);
        if (m_drawAlloc->capacity < cells * 32)
            m_drawAlloc->resize(cells * 32);
    }

    m_tileCache = dtAllocTileCache();
    if (!m_tileCache)
    {
        fclose(fp);
        Ogre::LogManager::getSingletonPtr()->logMessage("Error: OgreDetourTileCache::loadAll(" + filename + "). Could not allocate tilecache.");
        return false;
    }
    // Older .nav files stored the agent values in cells, see configure. Always derive them in world units from the stored recast config.
    header.cacheParams.walkableHeight = static_cast<float>(header.recastConfig.walkableHeight) * header.recastConfig.ch;
    header.cacheParams.walkableRadius = static_cast<float>(header.recastConfig.walkableRadius) * header.recastConfig.cs;
    header.cacheParams.walkableClimb = static_cast<float>(header.recastConfig.walkableClimb) * header.recastConfig.ch;

    status = m_tileCache->init(&header.cacheParams, m_talloc, m_tcomp, m_tmproc);
    if (dtStatusFailed(status))
    {
        fclose(fp);
        Ogre::LogManager::getSingletonPtr()->logMessage("Error: OgreDetourTileCache::loadAll(" + filename + "). Could not init tilecache.");
        return false;
    }

    m_ctx = m_recast->m_ctx;

    memcpy(&m_cfg, &header.recastConfig, sizeof(rcConfig));

    // Read tiles.
    for (int i = 0; i < header.numTiles; ++i)
    {
        TileCacheTileHeader tileHeader;
        fread(&tileHeader, sizeof(tileHeader), 1, fp);
        if (!tileHeader.tileRef || !tileHeader.dataSize)
            break;

        unsigned char* data = (unsigned char*)dtAlloc(tileHeader.dataSize, DT_ALLOC_PERM);
        if (!data) break;
        memset(data, 0, tileHeader.dataSize);
        fread(data, tileHeader.dataSize, 1, fp);

        dtCompressedTileRef tile = 0;
        m_tileCache->addTile(data, tileHeader.dataSize, DT_COMPRESSEDTILE_FREE_DATA, &tile);

        if (tile)
            m_tileCache->buildNavMeshTile(tile, m_recast->m_navMesh);
    }

    fclose(fp);


    // Init recast navmeshquery with created navmesh (in OgreRecast component)
    m_recast->m_navQuery = dtAllocNavMeshQuery();
    m_recast->m_navQuery->init(m_recast->m_navMesh, NAV_QUERY_MAX_NODES);


    // Config
    // TODO handle this nicer, also inputGeom is not inited, making some functions crash
    m_cellSize = m_cfg.cs;
    m_tileSize = m_cfg.tileSize;

    // cache bounding box
    const float* bmin = m_cfg.bmin;
    const float* bmax = m_cfg.bmax;

    // Copy loaded config back to recast module
    memcpy(&m_recast->m_cfg, &m_cfg, sizeof(rcConfig));

    m_tileSize = m_cfg.tileSize;
    m_cellSize = m_cfg.cs;
    m_tcparams = header.cacheParams;

    // Determine grid size (number of tiles) based on bounding box and grid cell size
    int gw = 0, gh = 0;
    rcCalcGridSize(bmin, bmax, m_cellSize, &gw, &gh);   // Calculates total size of voxel grid
    const int ts = m_tileSize;
    const int tw = (gw + ts - 1) / ts;    // Tile width
    const int th = (gh + ts - 1) / ts;    // Tile height
    m_tw = tw;
    m_th = th;


    Ogre::LogManager::getSingletonPtr()->logMessage("Total Voxels: " + Ogre::StringConverter::toString(gw) + " x " + Ogre::StringConverter::toString(gh));
    Ogre::LogManager::getSingletonPtr()->logMessage("Tilesize: " + Ogre::StringConverter::toString(m_tileSize) + "  Cellsize: " + Ogre::StringConverter::toString(m_cellSize));
    Ogre::LogManager::getSingletonPtr()->logMessage("Tiles: " + Ogre::StringConverter::toString(m_tw) + " x " + Ogre::StringConverter::toString(m_th));


    // Max tiles and max polys affect how the tile IDs are caculated.
    // There are 22 bits available for identifying a tile and a polygon.
    int tileBits = rcMin((int)dtIlog2(dtNextPow2(tw * th * EXPECTED_LAYERS_PER_TILE)), 14);
    if (tileBits > 14) tileBits = 14;
    int polyBits = 22 - tileBits;
    m_maxTiles = 1 << tileBits;
    m_maxPolysPerTile = 1 << polyBits;
    Ogre::LogManager::getSingletonPtr()->logMessage("Max Tiles: " + Ogre::StringConverter::toString(m_maxTiles));
    Ogre::LogManager::getSingletonPtr()->logMessage("Max Polys: " + Ogre::StringConverter::toString(m_maxPolysPerTile));
    // End config ////


    // Build initial meshes
    // Builds detour compatible navmesh from all tiles.
    // A tile will have to be rebuilt if something changes, eg. a temporary obstacle is placed on it.
    for (int y = 0; y < m_th; ++y)
        for (int x = 0; x < m_tw; ++x)
            m_tileCache->buildNavMeshTilesAt(x, y, m_recast->m_navMesh); // This immediately builds the tile, without the need of a dtTileCache::update()

    //    m_cacheBuildTimeMs = ctx->getAccumulatedTime(RC_TIMER_TOTAL)/1000.0f;
    m_cacheBuildMemUsage = m_talloc->high;


    // Count the total size of all generated tiles of the tiled navmesh
    const dtNavMesh* nav = m_recast->m_navMesh;
    int navmeshMemUsage = 0;
    for (int i = 0; i < nav->getMaxTiles(); ++i)
    {
        const dtMeshTile* tile = nav->getTile(i);
        if (tile->header)
            navmeshMemUsage += tile->dataSize;
    }


    Ogre::LogManager::getSingletonPtr()->logMessage("Navmesh Mem Usage = " + Ogre::StringConverter::toString(navmeshMemUsage / 1024.0f) + " kB");
    Ogre::LogManager::getSingletonPtr()->logMessage("Tilecache Mem Usage = " + Ogre::StringConverter::toString(m_cacheCompressedSize / 1024.0f) + " kB");

    // Runtime obstacles must use dtTileCache temp obstacle API because original
    // rasterization geometry is unavailable — buildTile() would return 0 tiles.
    mloadedFromDisk = true;

    return true;
}

void OgreDetourTileCache::createEmptyInputGeom(void)
{
    if (nullptr == m_geom)
    {
        m_geom = new InputGeom();
        // Must init m_tmproc so MeshProcess has a valid geom pointer.
        // Without this, rasterizeTileLayers crashes even though m_geom is set.
        if (nullptr != m_tmproc)
            m_tmproc->init(m_geom);
    }
}

// ===========================================================================
// Jump and drop links (side scroller: Y-up = gravity, x = level direction, z = depth)
// ===========================================================================

namespace
{
    struct JumpLedge
    {
        float x;
        float y;
        float zMin;
        float zMax;
        int dir; // +1 = strip ends to the right (+x), -1 = strip ends to the left (-x)
        float yAcross; // Seam only: height of the surface on the other side.
    };
}

void OgreDetourTileCache::setTileSize(int tileSize)
{
    tileSize = tileSize - (tileSize % 8);
    if (tileSize < 16 || tileSize > 128)
        tileSize = 48;

    m_tileSize = tileSize;

    if (m_talloc->capacity < m_tileSize * m_tileSize * 32)
        m_talloc->resize(m_tileSize * m_tileSize * 32);
    if (m_drawAlloc->capacity < m_tileSize * m_tileSize * 32)
        m_drawAlloc->resize(m_tileSize * m_tileSize * 32);
}

void OgreDetourTileCache::rebuildAllNavMeshTiles(void)
{
    if (nullptr == m_tileCache || nullptr == m_recast || nullptr == m_recast->m_navMesh)
        return;

    for (int y = 0; y < m_th; ++y)
        for (int x = 0; x < m_tw; ++x)
            m_tileCache->buildNavMeshTilesAt(x, y, m_recast->m_navMesh);

    if (m_isDrawing)
        m_needsRedraw = true;
}

void OgreDetourTileCache::clearJumpLinks(void)
{
    if (nullptr == m_geom || 0 == m_geom->getOffMeshConnectionCount())
        return;

    std::unique_lock<std::shared_mutex> writeLock(m_recast->m_navMeshMutex);

    while (m_geom->getOffMeshConnectionCount() > 0)
        m_geom->deleteOffMeshConnection(m_geom->getOffMeshConnectionCount() - 1);

    rebuildAllNavMeshTiles();
}

void OgreDetourTileCache::setLane(bool enabled, float laneZ)
{
    if (nullptr == m_tmproc)
        return;

    if (enabled == m_tmproc->m_laneEnabled && (false == enabled || fabsf(laneZ - m_tmproc->m_laneZ) < 0.001f))
        return;

    m_tmproc->m_laneEnabled = enabled;
    m_tmproc->m_laneZ = laneZ;

    if (nullptr == m_tileCache || nullptr == m_recast || nullptr == m_recast->m_navMesh)
        return;

    // The poly flags are set while a tile is built (MeshProcess), so all tiles are built again.
    std::unique_lock<std::shared_mutex> writeLock(m_recast->m_navMeshMutex);
    rebuildAllNavMeshTiles();

    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[OgreDetourTileCache] setLane: enabled=" + Ogre::StringConverter::toString(enabled) + " laneZ=" + Ogre::StringConverter::toString(laneZ));
}

bool OgreDetourTileCache::getLaneEnabled(void) const
{
    return nullptr != m_tmproc && true == m_tmproc->m_laneEnabled;
}

float OgreDetourTileCache::getLaneZ(void) const
{
    return nullptr != m_tmproc ? m_tmproc->m_laneZ : 0.0f;
}

int OgreDetourTileCache::getJumpLinkCount(void) const
{
    if (nullptr == m_geom)
        return 0;
    return m_geom->getOffMeshConnectionCount();
}

int OgreDetourTileCache::generateJumpLinks(float maxJumpUp, float maxDrop, float maxJumpDistance)
{
    if (nullptr == m_tileCache || nullptr == m_recast || nullptr == m_recast->m_navMesh || nullptr == m_recast->m_navQuery || nullptr == m_geom)
        return 0;

    std::unique_lock<std::shared_mutex> writeLock(m_recast->m_navMeshMutex);

    // Remove old links. The navmesh still contains their off-mesh polys until the rebuild below, they are skipped.
    while (m_geom->getOffMeshConnectionCount() > 0)
        m_geom->deleteOffMeshConnection(m_geom->getOffMeshConnectionCount() - 1);

    const dtNavMesh* nav = m_recast->m_navMesh;
    dtNavMeshQuery* query = m_recast->m_navQuery;
    const dtQueryFilter* filter = m_recast->mFilter;

    const float agentRadius = m_recast->m_agentRadius;
    const float halfHeight = m_recast->m_agentHeight * 0.5f;
    const float climb = m_recast->m_agentMaxClimb;
    // Attention: Detour connects an off-mesh link only inside its start tile or to a direct neighbour tile.
    const float maxHorizontal = dtMin(maxJumpDistance, getTileSize() - 0.2f);
    const float linkRadius = dtMax(0.5f, agentRadius);
    // Horizontal distance from a ledge to the point where the agent lands below it (clear of the block side).
    const float probeOffset = agentRadius * 2.0f + 0.3f;
    const bool canRaycast = nullptr != m_geom->getChunkyMesh() && m_geom->getTriCount() > 0;

    // Walkable surface at about the same height right across an open polygon edge. Attention: the tile cache splits the walkable areas of a
    // tile into height layers (e.g. a platform partly below another platform: the part below the upper one lands in another layer than the
    // rest). Detour never connects two layers of the same tile, so the platform gets an open edge in the middle (a seam). That is no ledge:
    // the agent can walk on. Treated as a ledge, it produced drop links from the middle of a platform down through it.
    auto surfaceAcross = [&](float x, float y, float z, float zHalf, dtPolyRef self, float* result) -> bool
    {
        const float center[3] = { x, y, z };
        const float halfExtents[3] = { 0.15f, climb + 0.05f, zHalf };
        dtPolyRef polys[32];
        int polyCount = 0;
        if (dtStatusFailed(query->queryPolygons(center, halfExtents, filter, polys, &polyCount, 32)))
            return false;
        for (int i = 0; i < polyCount; ++i)
        {
            if (polys[i] == self)
                continue;
            float closest[3];
            if (dtStatusFailed(query->closestPointOnPoly(polys[i], center, closest, nullptr)))
                continue;
            if (fabsf(closest[0] - x) < 0.1f && fabsf(closest[1] - y) <= climb)
            {
                dtVcopy(result, closest);
                return true;
            }
        }
        return false;
    };

    // ── 1. Collect ledges ───────────────────────────────────────────────────
    std::vector<JumpLedge> ledges;
    std::vector<JumpLedge> seams;

    for (int ti = 0; ti < nav->getMaxTiles(); ++ti)
    {
        const dtMeshTile* tile = nav->getTile(ti);
        if (nullptr == tile || nullptr == tile->header)
            continue;

        const dtPolyRef base = nav->getPolyRefBase(tile);

        for (int pi = 0; pi < tile->header->polyCount; ++pi)
        {
            const dtPoly* poly = &tile->polys[pi];
            if (poly->getType() != DT_POLYTYPE_GROUND)
                continue;
            // Left out by the lane (beside it in the depth), see setLane.
            if (0 == poly->flags)
                continue;

            const int nv = poly->vertCount;
            float cx = 0.0f;
            for (int v = 0; v < nv; ++v)
                cx += tile->verts[poly->verts[v] * 3 + 0];
            cx /= static_cast<float>(nv);

            for (int j = 0; j < nv; ++j)
            {
                // An edge with a link (internal neighbour or neighbour tile) is walkable, no ledge.
                bool connected = false;
                for (unsigned int k = poly->firstLink; k != DT_NULL_LINK; k = tile->links[k].next)
                {
                    if (tile->links[k].edge == j)
                    {
                        connected = true;
                        break;
                    }
                }
                if (true == connected)
                    continue;

                const float* va = &tile->verts[poly->verts[j] * 3];
                const float* vb = &tile->verts[poly->verts[(j + 1) % nv] * 3];
                const float dx = vb[0] - va[0];
                const float dz = vb[2] - va[2];

                // Edges running along x are the front/back border of a strip (depth), not a ledge.
                if (fabsf(dz) < fabsf(dx) || fabsf(dz) < 0.05f)
                    continue;

                const float mx = (va[0] + vb[0]) * 0.5f;
                if (fabsf(mx - cx) < 0.01f)
                    continue;

                JumpLedge ledge;
                ledge.dir = mx > cx ? 1 : -1;
                ledge.x = mx;
                ledge.zMin = dtMin(va[2], vb[2]);
                ledge.zMax = dtMax(va[2], vb[2]);
                ledge.y = (va[1] + vb[1]) * 0.5f;

                // More exact height from the detail mesh, slightly inside the polygon.
                float inside[3] = { mx - ledge.dir * 0.05f, ledge.y, (ledge.zMin + ledge.zMax) * 0.5f };
                float h = 0.0f;
                if (dtStatusSucceed(query->getPolyHeight(base | static_cast<dtPolyRef>(pi), inside, &h)))
                    ledge.y = h;

                // A seam between two layers of the same tile: walkable on the other side, at the same height.
                float across[3];
                if (true == surfaceAcross(mx + static_cast<float>(ledge.dir) * 0.25f, ledge.y, (ledge.zMin + ledge.zMax) * 0.5f, dtMax(0.3f, (ledge.zMax - ledge.zMin) * 0.5f), base | static_cast<dtPolyRef>(pi), across))
                {
                    ledge.yAcross = across[1];
                    bool mergedSeam = false;
                    for (auto& other : seams)
                    {
                        if (fabsf(other.x - ledge.x) < 0.3f && fabsf(other.y - ledge.y) < 0.3f && ledge.zMin <= other.zMax + 0.3f && ledge.zMax >= other.zMin - 0.3f)
                        {
                            other.zMin = dtMin(other.zMin, ledge.zMin);
                            other.zMax = dtMax(other.zMax, ledge.zMax);
                            mergedSeam = true;
                            break;
                        }
                    }
                    if (false == mergedSeam)
                        seams.push_back(ledge);
                    continue;
                }
                ledge.yAcross = ledge.y;

                // Merge with a ledge of the same strip end (an end can be split into several polygon edges).
                bool merged = false;
                for (auto& other : ledges)
                {
                    if (other.dir == ledge.dir && fabsf(other.x - ledge.x) < 0.3f && fabsf(other.y - ledge.y) < 0.3f
                        && ledge.zMin <= other.zMax + 0.3f && ledge.zMax >= other.zMin - 0.3f)
                    {
                        other.zMin = dtMin(other.zMin, ledge.zMin);
                        other.zMax = dtMax(other.zMax, ledge.zMax);
                        merged = true;
                        break;
                    }
                }
                if (false == merged)
                    ledges.push_back(ledge);
            }
        }
    }

    // Side scroller lane: only ledges on the lane, and the links start and end on it (the agent runs along the lane).
    if (nullptr != m_tmproc && true == m_tmproc->m_laneEnabled)
    {
        const float laneZ = m_tmproc->m_laneZ;
        std::vector<JumpLedge> laneLedges;
        for (const JumpLedge& ledge : ledges)
        {
            if (laneZ < ledge.zMin - 0.3f || laneZ > ledge.zMax + 0.3f)
                continue;
            JumpLedge laneLedge = ledge;
            laneLedge.zMin = laneZ;
            laneLedge.zMax = laneZ;
            laneLedges.push_back(laneLedge);
        }
        ledges.swap(laneLedges);

        std::vector<JumpLedge> laneSeams;
        for (const JumpLedge& seam : seams)
        {
            if (laneZ < seam.zMin - 0.3f || laneZ > seam.zMax + 0.3f)
                continue;
            JumpLedge laneSeam = seam;
            laneSeam.zMin = laneZ;
            laneSeam.zMax = laneZ;
            laneSeams.push_back(laneSeam);
        }
        seams.swap(laneSeams);
    }

    // ── 2. Helpers ──────────────────────────────────────────────────────────
    auto segmentBlocked = [&](const float* a, const float* b) -> bool
    {
        if (false == canRaycast)
            return false;
        float src[3] = { a[0], a[1], a[2] };
        float dst[3] = { b[0], b[1], b[2] };
        float t = 1.0f;
        // Both directions, because the triangle test only hits front faces.
        if (true == m_geom->raycastMesh(src, dst, t))
            return true;
        t = 1.0f;
        return m_geom->raycastMesh(dst, src, t);
    };

    // Up-over-down arc at agent half height. Rejects jumps through blocks, walls or ceilings.
    auto arcClear = [&](const float* from, const float* to) -> bool
    {
        const float apex = dtMax(from[1], to[1]) + halfHeight + 0.3f;
        float p0[3] = { from[0], from[1] + halfHeight, from[2] };
        float p1[3] = { from[0], apex, from[2] };
        float p2[3] = { to[0], apex, to[2] };
        float p3[3] = { to[0], to[1] + halfHeight, to[2] };
        return false == segmentBlocked(p0, p1) && false == segmentBlocked(p1, p2) && false == segmentBlocked(p2, p3);
    };

    // Highest walkable point at x in the height range [yBottom, yTop].
    auto findGroundBelow = [&](float x, float yTop, float yBottom, float z, float zHalf, float* result) -> bool
    {
        if (yTop <= yBottom)
            return false;
        const float center[3] = { x, (yTop + yBottom) * 0.5f, z };
        const float halfExtents[3] = { 0.25f, (yTop - yBottom) * 0.5f, zHalf };
        dtPolyRef polys[64];
        int polyCount = 0;
        if (dtStatusFailed(query->queryPolygons(center, halfExtents, filter, polys, &polyCount, 64)))
            return false;

        bool found = false;
        float bestY = -FLT_MAX;
        for (int i = 0; i < polyCount; ++i)
        {
            const float pos[3] = { x, yTop, z };
            float closest[3];
            if (dtStatusFailed(query->closestPointOnPoly(polys[i], pos, closest, nullptr)))
                continue;
            if (fabsf(closest[0] - x) > 0.3f || closest[1] > yTop || closest[1] < yBottom)
                continue;
            if (closest[1] > bestY)
            {
                bestY = closest[1];
                dtVcopy(result, closest);
                found = true;
            }
        }
        return found;
    };

    int skippedFull = 0;
    int arcRejected = 0;
    auto addLink = [&](const float* a, const float* b, bool bidir, const char* kind) -> void
    {
        // Skip a link that duplicates an existing one (same two places, any direction).
        const int count = m_geom->getOffMeshConnectionCount();
        const float* verts = m_geom->getOffMeshConnectionVerts();
        for (int i = 0; i < count; ++i)
        {
            const float* s = &verts[i * 6];
            const float* e = &verts[i * 6 + 3];
            if ((dtVdistSqr(s, a) < 1.0f && dtVdistSqr(e, b) < 1.0f) || (dtVdistSqr(s, b) < 1.0f && dtVdistSqr(e, a) < 1.0f))
                return;
        }
        // Attention: Must match InputGeom::MAX_OFFMESH_CONNECTIONS (RecastInputGeom.h), addOffMeshConnection ignores more.
        if (count >= 1024)
        {
            ++skippedFull;
            return;
        }
        m_geom->addOffMeshConnection(a, b, linkRadius, static_cast<unsigned char>(bidir ? DT_OFFMESH_CON_BIDIR : 0), SAMPLE_POLYAREA_JUMP, SAMPLE_POLYFLAGS_JUMP);
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, Ogre::String("[OgreDetourTileCache] generateJumpLinks: ") + kind + " " + Ogre::StringConverter::toString(Ogre::Vector3(a[0], a[1], a[2]))
            + (bidir ? " <-> " : " -> ") + Ogre::StringConverter::toString(Ogre::Vector3(b[0], b[1], b[2])));
    };

    // ── 3. Gap jumps between two opposite ledges ────────────────────────────
    for (size_t i = 0; i < ledges.size(); ++i)
    {
        const JumpLedge& a = ledges[i];
        for (size_t j = i + 1; j < ledges.size(); ++j)
        {
            const JumpLedge& b = ledges[j];
            if (a.dir != -b.dir)
                continue;
            // b must lie in front of a (and a in front of b).
            if ((b.x - a.x) * static_cast<float>(a.dir) <= 0.05f)
                continue;

            float pa[3] = { a.x, a.y, (a.zMin + a.zMax) * 0.5f };
            float pb[3] = { b.x, b.y, (b.zMin + b.zMax) * 0.5f };
            const float hx = pb[0] - pa[0];
            const float hz = pb[2] - pa[2];
            if (sqrtf(hx * hx + hz * hz) > maxHorizontal)
                continue;

            const float dy = b.y - a.y;
            const bool aToB = dy <= maxJumpUp && -dy <= maxDrop;
            const bool bToA = -dy <= maxJumpUp && dy <= maxDrop;
            if (false == aToB && false == bToA)
                continue;
            if (false == arcClear(pa, pb))
            {
                ++arcRejected;
                continue;
            }

            if (true == aToB)
                addLink(pa, pb, bToA, "gap");
            else
                addLink(pb, pa, false, "gap");
        }
    }

    // ── 4. Drops from a ledge to the ground in front of and below it ────────
    for (const JumpLedge& l : ledges)
    {
        float pl[3] = { l.x, l.y, (l.zMin + l.zMax) * 0.5f };
        const float px = l.x + static_cast<float>(l.dir) * probeOffset;
        const float zHalf = dtMax(0.5f, (l.zMax - l.zMin) * 0.5f);
        float ground[3];
        if (false == findGroundBelow(px, l.y - climb - 0.05f, l.y - maxDrop, pl[2], zHalf, ground))
            continue;
        if (false == arcClear(pl, ground))
        {
            ++arcRejected;
            continue;
        }

        // Two-way, if the agent can jump up again.
        addLink(pl, ground, (l.y - ground[1]) <= maxJumpUp, "drop");
    }

    // ── 5. Seams: short two-way links across, the agent just walks over them ──
    for (const JumpLedge& s : seams)
    {
        const float z = (s.zMin + s.zMax) * 0.5f;
        const float a[3] = { s.x - static_cast<float>(s.dir) * 0.3f, s.y, z };
        const float b[3] = { s.x + static_cast<float>(s.dir) * 0.3f, s.yAcross, z };
        addLink(a, b, true, "seam");
    }

    rebuildAllNavMeshTiles();

    const int linkCount = m_geom->getOffMeshConnectionCount();
    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[OgreDetourTileCache] generateJumpLinks: ledges=" + Ogre::StringConverter::toString(static_cast<int>(ledges.size()))
        + " seams=" + Ogre::StringConverter::toString(static_cast<int>(seams.size())) + " arcRejected=" + Ogre::StringConverter::toString(arcRejected) + " triangles=" + Ogre::StringConverter::toString(m_geom->getTriCount())
        + " links=" + Ogre::StringConverter::toString(linkCount) + " (maxJumpUp=" + Ogre::StringConverter::toString(maxJumpUp) + " maxDrop=" + Ogre::StringConverter::toString(maxDrop)
        + " maxJumpDistance=" + Ogre::StringConverter::toString(maxHorizontal) + (canRaycast ? "" : ", no input geometry for the arc test") + ")");
    if (skippedFull > 0)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[OgreDetourTileCache] generateJumpLinks: link limit 1024 reached, " + Ogre::StringConverter::toString(skippedFull) + " links skipped.");
    }
    return linkCount;
}

void OgreDetourTileCache::drawJumpLinks(void)
{
    if (nullptr == m_geom || nullptr == m_recast)
        return;

    const int count = m_geom->getOffMeshConnectionCount();
    const float* verts = m_geom->getOffMeshConnectionVerts();
    const unsigned char* dirs = m_geom->getOffMeshConnectionDirs();
    const float offset = m_recast->m_navMeshEdgesOffsetFromGround;

    for (int i = 0; i < count; ++i)
    {
        const float* s = &verts[i * 6];
        const float* e = &verts[i * 6 + 3];
        const float apex = dtMax(s[1], e[1]) + 0.5f;
        const Ogre::ColourValue colour = (dirs[i] & DT_OFFMESH_CON_BIDIR) ? Ogre::ColourValue(1.0f, 0.55f, 0.0f, 1.0f) : Ogre::ColourValue(0.2f, 0.8f, 1.0f, 1.0f);

        const Ogre::Vector3 p0(s[0], s[1] + offset, s[2]);
        const Ogre::Vector3 p1(s[0], apex, s[2]);
        const Ogre::Vector3 p2(e[0], apex, e[2]);
        const Ogre::Vector3 p3(e[0], e[1] + offset, e[2]);
        m_recast->m_navVisual.addEdge(p0, p1, colour);
        m_recast->m_navVisual.addEdge(p1, p2, colour);
        m_recast->m_navVisual.addEdge(p2, p3, colour);
    }
}
