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

#ifndef __OgreRecastDefinitions_h_
#define __OgreRecastDefinitions_h_



/**
  * This file sets up all definitions needed by Recast/Detour.
  * Most of it is just taken from the official demo application.
  **/

  // recast/detour stuff
#include "Recast/Recast.h"
#include "Detour/DetourNavMesh.h"
#include "Detour/DetourNavMeshBuilder.h"
#include "Detour/DetourNavMeshQuery.h"

#define MAX_PATHSLOT      128   // how many paths we can store
#define MAX_PATHPOLY      8192  // max number of polygons in a path (was 2048 — too small for large/winding mazes)
#define MAX_PATHVERT      4096  // max verts in a straight path
// Node pool size for the A* search. 2048 is the Recast-demo default and is
// too small for a large maze with many dead ends / long detours — the
// search runs out of nodes (DT_OUT_OF_NODES) before it reaches the goal.
#define NAV_QUERY_MAX_NODES 16384

// structure for storing output straight line paths
typedef struct
{
    float PosX[MAX_PATHVERT];
    float PosY[MAX_PATHVERT];
    float PosZ[MAX_PATHVERT];
    // DT_STRAIGHTPATH_* flags per vertex. DT_STRAIGHTPATH_OFFMESH_CONNECTION: a jump/drop link starts here, the next vertex is its end.
    unsigned char Flags[MAX_PATHVERT];
    int MaxVertex;
    int Target;
}
PATHDATA;

// These are just sample areas to use consistent values across the samples.
// The use should specify these base on his needs.

// bzn most aren't used yet, just SAMPLE_POLYAREA_GROUND and SAMPLE_POLYFLAGS_WALK
enum SamplePolyAreas
{
    SAMPLE_POLYAREA_GROUND,
    SAMPLE_POLYAREA_WATER,
    SAMPLE_POLYAREA_ROAD,
    SAMPLE_POLYAREA_DOOR,
    SAMPLE_POLYAREA_GRASS,
    SAMPLE_POLYAREA_JUMP,
};
enum SamplePolyFlags
{
    SAMPLE_POLYFLAGS_WALK = 0x01,      // Ability to walk (ground, grass, road)
    SAMPLE_POLYFLAGS_SWIM = 0x02,      // Ability to swim (water).
    SAMPLE_POLYFLAGS_DOOR = 0x04,      // Ability to move through doors.
    SAMPLE_POLYFLAGS_JUMP = 0x08,      // Ability to jump.
    SAMPLE_POLYFLAGS_DISABLED = 0x10,		// Disabled polygon
    SAMPLE_POLYFLAGS_ALL = 0xffff      // All abilities.
};


#endif // #ifndef __OgreRecastDefinitions_h_
