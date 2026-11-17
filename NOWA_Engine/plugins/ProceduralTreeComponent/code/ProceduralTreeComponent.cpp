/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#include "NOWAPrecompiled.h"
#include "ProceduralTreeComponent.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/GameObjectFactory.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "main/Events.h"
#include "modules/GraphicsModule.h"
#include "modules/LuaScriptApi.h"
#include "modules/OgreNewtModule.h"
#include "shader/HlmsWind.h"
#include "utilities/Helper.h"
#include "utilities/MathHelper.h"
#include "utilities/XMLConverter.h"

#include "OgreHlmsManager.h"
#include "OgreHlmsPbs.h"
#include "OgreHlmsPbsDatablock.h"
#include "OgreItem.h"
#include "OgreMesh2.h"
#include "OgreMeshManager2.h"
#include "OgreSubMesh2.h"
#include "Vao/OgreVaoManager.h"
#include "Vao/OgreVertexArrayObject.h"

#include "OgreAbiUtils.h"

#include "OgreNewt_BasicJoints.h"
#include "OgreNewt_Body.h"
#include "OgreNewt_CollisionPrimitives.h"

#include <map>

// =============================================================================
// ProceduralTreeComponent - procedural trees, up to a giant tree the player climbs.
//
// Built like ProceduralMountainComponent: no serialized geometry, the attributes plus Seed reproduce the tree
// exactly. The generator (between the GENERATOR markers) only uses Ogre math, it grows a list of limbs (trunk,
// branches, twigs) as polylines with radii and turns each limb into a tube, then puts leaf cluster cards on the outer
// parts. Bark and leaves are two Items on the same node, so the leaf shadows can be switched off on their own.
// Walkable branches (Play Plane) are cut out of those Items at simulation start: each gets its own node, Items, a dynamic
// body with capsule collision and a spring hinge to the world at its pivot on the trunk axis.
// =============================================================================

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    // ---- TREE GENERATOR BEGIN ----
    namespace
    {
        enum TreeSideMode
        {
            TREE_SIDE_RANDOM = 0,
            TREE_SIDE_ALTERNATE,
            TREE_SIDE_SPIRAL,
            TREE_SIDE_PLAY_PLANE
        };

        struct TreeParams
        {
            int seed;
            Ogre::Real trunkHeight;
            Ogre::Real radiusBottom;
            Ogre::Real radiusTop;
            Ogre::Real bend;
            Ogre::Real noise;
            Ogre::Real rootFlare;
            int branchCount;
            Ogre::Real spacing;
            Ogre::Real jitter;
            Ogre::Real startHeight;
            int perWhorl;
            int sideMode;
            Ogre::Real angleDegree;
            Ogre::Real length;
            Ogre::Real lengthFalloff;
            Ogre::Real droop;
            Ogre::Real radiusFactor;
            int levels;
            int twigs;
            Ogre::Real tilingU;
            Ogre::Real tilingV;
            int radialSegments;
            Ogre::Real detail;
            Ogre::Real leafSize;
            Ogre::Real leafDensity;
            Ogre::Real leafStart;
            // Wind sway of the branches (weight in the uv1 channel), 0 = rigid
            Ogre::Real branchSway;
            // Walkable Branches on: the play plane main branches are rigid, the physics moves them
            bool rigidPlayPlane;
            // Play Plane: the main branches lean in z right at the trunk and then run along trunk z + this offset
            Ogre::Real playPlaneZOffset;
        };

        // One limb: a polyline with a radius per point. Level 0 = trunk, 1 = branch, 2 and 3 = twigs.
        struct TreeLimb
        {
            std::vector<Ogre::Vector3> points;
            std::vector<Ogre::Real> radii;
            // Wind sway weight per point: 0 on the trunk, growing towards the tips, continuous where a twig starts
            std::vector<Ogre::Real> sway;
            int level;
            // Main branch grown exactly left / right in the plane of the game (stage 3 makes these walkable)
            bool inPlayPlane;
            // Main branch this limb belongs to, 1..n (0 = trunk). Leaves carry it for the per-branch sway.
            int branchId;
            // A play plane branch or one of its twigs: twigs and leaves stay up or behind, never in front of the walkway
            bool playPlaneFamily;
        };

        // Deterministic integer hash in 0..1, the same on every machine (no std::rand, no distributions).
        inline Ogre::Real treeHash(int a, int b, int c)
        {
            uint32_t h = static_cast<uint32_t>(a) * 374761393u + static_cast<uint32_t>(b) * 668265263u + static_cast<uint32_t>(c) * 2246822519u;
            h = (h ^ (h >> 13)) * 1274126177u;
            h = h ^ (h >> 16);
            return static_cast<Ogre::Real>(h & 0x00FFFFFFu) / static_cast<Ogre::Real>(0x01000000u);
        }

        // Sequential random numbers for the layout, seeded from Seed. Only ever used in the same order, so the
        // tree stays deterministic.
        struct TreeRandom
        {
            uint32_t state;

            explicit TreeRandom(int seed) : state(static_cast<uint32_t>(seed) * 2654435761u + 0x9E3779B9u)
            {
                if (0 == this->state)
                {
                    this->state = 0x12345678u;
                }
                // Warm up, neighbouring seeds start far apart
                for (int i = 0; i < 4; ++i)
                {
                    this->next();
                }
            }

            Ogre::Real next(void)
            {
                // xorshift32
                this->state ^= this->state << 13;
                this->state ^= this->state >> 17;
                this->state ^= this->state << 5;
                return static_cast<Ogre::Real>(this->state >> 8) / static_cast<Ogre::Real>(0x01000000u);
            }

            Ogre::Real range(Ogre::Real minValue, Ogre::Real maxValue)
            {
                return minValue + (maxValue - minValue) * this->next();
            }
        };

        // Smooth 1D value noise in 0..1
        inline Ogre::Real treeNoise(Ogre::Real x, int channel, int seed)
        {
            const Ogre::Real floorX = std::floor(x);
            const int i = static_cast<int>(floorX);
            const Ogre::Real f = x - floorX;
            const Ogre::Real s = f * f * (3.0f - 2.0f * f);
            const Ogre::Real a = treeHash(i, channel, seed);
            const Ogre::Real b = treeHash(i + 1, channel, seed);
            return a + (b - a) * s;
        }

        inline Ogre::Real treeClamp(Ogre::Real value, Ogre::Real minValue, Ogre::Real maxValue)
        {
            return std::max(minValue, std::min(maxValue, value));
        }

        // Trunk axis at height fraction t (0 = foot, 1 = top)
        Ogre::Vector3 trunkPoint(const TreeParams& p, Ogre::Real t)
        {
            const Ogre::Real height = p.trunkHeight;
            const Ogre::Real bendX = height * p.bend * (treeNoise(t * 2.0f, 11, p.seed) - 0.5f) * 2.0f * t;
            // Less bend towards and away from the camera, the trunk mostly sways in the plane of the game. A climbing tree
            // (Play Plane) stays exactly in it, else its branches would leave the plane the player walks in.
            const Ogre::Real bendZ = (TREE_SIDE_PLAY_PLANE == p.sideMode) ? 0.0f : 0.4f * height * p.bend * (treeNoise(t * 2.0f, 12, p.seed) - 0.5f) * 2.0f * t;
            return Ogre::Vector3(bendX, height * t, bendZ);
        }

        Ogre::Real trunkRadius(const TreeParams& p, Ogre::Real t)
        {
            Ogre::Real radius = p.radiusBottom + (p.radiusTop - p.radiusBottom) * std::pow(treeClamp(t, 0.0f, 1.0f), 0.85f);
            // Bumps, about one per 1.5 meters
            radius *= 1.0f + p.noise * (treeNoise(t * p.trunkHeight * 0.7f, 13, p.seed) * 2.0f - 1.0f);
            // Root flare on the lowest 10 percent
            const Ogre::Real flareT = std::max(0.0f, 1.0f - t / 0.1f);
            radius *= 1.0f + (p.rootFlare - 1.0f) * flareT * flareT;
            return std::max(0.005f, radius);
        }

        // Point and direction at fraction u along a limb polyline
        void sampleLimb(const TreeLimb& limb, Ogre::Real u, Ogre::Vector3& outPoint, Ogre::Vector3& outDirection, Ogre::Real& outRadius)
        {
            const size_t count = limb.points.size();
            const Ogre::Real f = treeClamp(u, 0.0f, 1.0f) * static_cast<Ogre::Real>(count - 1);
            size_t index = static_cast<size_t>(f);
            if (index >= count - 1)
            {
                index = count - 2;
            }
            const Ogre::Real local = f - static_cast<Ogre::Real>(index);
            outPoint = limb.points[index] + (limb.points[index + 1] - limb.points[index]) * local;
            outRadius = limb.radii[index] + (limb.radii[index + 1] - limb.radii[index]) * local;
            outDirection = limb.points[index + 1] - limb.points[index];
            outDirection.normalise();
        }

        // Sway weight at fraction u along a limb
        Ogre::Real limbSwayAt(const TreeLimb& limb, Ogre::Real u)
        {
            const size_t count = limb.sway.size();
            if (count < 2)
            {
                return 0.0f;
            }
            const Ogre::Real f = treeClamp(u, 0.0f, 1.0f) * static_cast<Ogre::Real>(count - 1);
            size_t index = static_cast<size_t>(f);
            if (index >= count - 1)
            {
                index = count - 2;
            }
            const Ogre::Real local = f - static_cast<Ogre::Real>(index);
            return limb.sway[index] + (limb.sway[index + 1] - limb.sway[index]) * local;
        }

        // Grows one branch or twig, and recursively its twigs
        void growLimb(const TreeParams& p, TreeRandom& random, const Ogre::Vector3& base, Ogre::Vector3 direction, Ogre::Real length, Ogre::Real baseRadius, int level, bool inPlayPlane, int branchId, bool playPlaneFamily, Ogre::Real baseSway,
            Ogre::Real zOffset, Ogre::Real zRamp, std::vector<TreeLimb>& limbs)
        {
            direction.normalise();

            TreeLimb limb;
            limb.level = level;
            limb.inPlayPlane = inPlayPlane;
            limb.branchId = branchId;
            limb.playPlaneFamily = playPlaneFamily;

            const int segments = static_cast<int>(treeClamp(std::floor(length * 2.0f * p.detail) + 3.0f, 3.0f, 40.0f));
            const Ogre::Real tipRadius = std::max(0.004f, baseRadius * 0.12f);

            // Wobble across the limb. A play plane branch only wobbles up and down, so it stays in the plane.
            Ogre::Vector3 across = (true == inPlayPlane) ? Ogre::Vector3::UNIT_Z.crossProduct(direction) : direction.perpendicular();
            if (across.squaredLength() < 1e-6f)
            {
                across = Ogre::Vector3::UNIT_Y;
            }
            across.normalise();

            const int noiseChannel = 100 + static_cast<int>(limbs.size());
            const Ogre::Real wobble = (1 == level) ? 0.06f : 0.1f;

            // Sway grows with the square of the distance from the base, like the droop. A walkable branch is moved by
            // its body, so it stays rigid itself (its twigs still sway a little).
            Ogre::Real swayGain = p.branchSway * ((1 == level) ? 1.0f : 0.6f);
            if (1 == level && true == inPlayPlane && true == p.rigidPlayPlane)
            {
                swayGain = 0.0f;
            }

            for (int s = 0; s <= segments; ++s)
            {
                const Ogre::Real u = static_cast<Ogre::Real>(s) / static_cast<Ogre::Real>(segments);
                Ogre::Vector3 point = base + direction * (length * u);
                // Droop grows with the square of the distance, like a cantilever
                point += Ogre::Vector3::NEGATIVE_UNIT_Y * (p.droop * length * u * u);
                point += across * ((treeNoise(u * 2.0f, noiseChannel, p.seed) - 0.5f) * 2.0f * wobble * length * u);
                // Z offset of a play plane branch: leans in z on the first zRamp meters (inside and right at the trunk),
                // then runs parallel to the trunk plane. Its twigs grow from these points, so they follow.
                if (0.0f != zOffset)
                {
                    const Ogre::Real r = treeClamp((length * u) / std::max(0.001f, zRamp), 0.0f, 1.0f);
                    point.z += zOffset * r * r * (3.0f - 2.0f * r);
                }

                limb.points.push_back(point);
                limb.radii.push_back(baseRadius + (tipRadius - baseRadius) * std::pow(u, 0.8f));
                limb.sway.push_back(baseSway + swayGain * u * u);
            }

            limbs.push_back(limb);

            if (level >= p.levels || p.twigs <= 0)
            {
                return;
            }

            // Twigs of twigs: half as many
            const int twigCount = (level >= 2) ? std::max(1, p.twigs / 2) : p.twigs;
            const size_t parentIndex = limbs.size() - 1;

            for (int k = 0; k < twigCount; ++k)
            {
                const Ogre::Real u0 = treeClamp(0.3f + 0.6f * (static_cast<Ogre::Real>(k) + 0.5f) / static_cast<Ogre::Real>(twigCount) + random.range(-0.05f, 0.05f), 0.25f, 0.92f);

                Ogre::Vector3 twigBase;
                Ogre::Vector3 parentDirection;
                Ogre::Real parentRadius;
                // limbs may have grown (reallocated) since, index instead of a reference
                sampleLimb(limbs[parentIndex], u0, twigBase, parentDirection, parentRadius);

                Ogre::Vector3 side;
                if (true == playPlaneFamily)
                {
                    // Twigs of a climbing branch grow up or away from the camera, never into the camera or under
                    // the walkway
                    side = Ogre::Vector3::UNIT_Y * random.range(0.3f, 1.0f) + Ogre::Vector3::NEGATIVE_UNIT_Z * random.range(0.0f, 1.0f);
                }
                else
                {
                    const Ogre::Real roll = random.range(0.0f, Ogre::Math::TWO_PI);
                    Ogre::Vector3 n = parentDirection.perpendicular();
                    n.normalise();
                    const Ogre::Vector3 b = parentDirection.crossProduct(n);
                    side = n * std::cos(roll) + b * std::sin(roll);
                    // A little upwards, twigs reach for the light
                    side += Ogre::Vector3::UNIT_Y * 0.35f;
                }
                side = side - parentDirection * side.dotProduct(parentDirection);
                if (side.squaredLength() < 1e-6f)
                {
                    side = Ogre::Vector3::UNIT_Y;
                }
                side.normalise();

                // 45 degrees to the parent
                const Ogre::Vector3 twigDirection = parentDirection * 0.7071f + side * 0.7071f;
                const Ogre::Real twigLength = length * 0.45f * (1.0f - 0.5f * u0) * random.range(0.8f, 1.2f);
                const Ogre::Real twigRadius = std::min(parentRadius * 0.6f, parentRadius * 0.9f);

                if (twigLength < 0.05f)
                {
                    continue;
                }

                const Ogre::Real twigSway = limbSwayAt(limbs[parentIndex], u0);
                growLimb(p, random, twigBase, twigDirection, twigLength, twigRadius, level + 1, false, branchId, playPlaneFamily, twigSway, 0.0f, 1.0f, limbs);
            }
        }

        // The whole skeleton: trunk first, then the branches from bottom to top
        void growTree(const TreeParams& p, std::vector<TreeLimb>& limbs)
        {
            TreeRandom random(p.seed);

            const Ogre::Real height = p.trunkHeight;

            // Trunk
            {
                TreeLimb trunk;
                trunk.level = 0;
                trunk.inPlayPlane = false;
                trunk.branchId = 0;
                trunk.playPlaneFamily = false;

                const int rings = static_cast<int>(treeClamp(std::floor(height * 1.5f * p.detail) + 4.0f, 6.0f, 160.0f));
                for (int i = 0; i <= rings; ++i)
                {
                    const Ogre::Real t = static_cast<Ogre::Real>(i) / static_cast<Ogre::Real>(rings);
                    trunk.points.push_back(trunkPoint(p, t));
                    trunk.radii.push_back(trunkRadius(p, t));
                    // The trunk stands still
                    trunk.sway.push_back(0.0f);
                }
                limbs.push_back(trunk);
            }

            if (p.levels < 1)
            {
                return;
            }

            // Branch heights
            const Ogre::Real topHeight = height * 0.93f;
            Ogre::Real startHeight = p.startHeight;
            if (startHeight >= topHeight)
            {
                startHeight = height * 0.3f;
            }

            std::vector<Ogre::Real> heights;
            if (p.branchCount > 0)
            {
                const Ogre::Real step = (topHeight - startHeight) / static_cast<Ogre::Real>(p.branchCount);
                for (int k = 0; k < p.branchCount; ++k)
                {
                    const Ogre::Real h = startHeight + step * (static_cast<Ogre::Real>(k) + 0.5f) + step * p.jitter * random.range(-0.5f, 0.5f);
                    heights.push_back(treeClamp(h, startHeight, topHeight));
                }
            }
            else
            {
                Ogre::Real h = startHeight;
                while (h <= topHeight && heights.size() < 512)
                {
                    heights.push_back(h);
                    h += std::max(0.2f, p.spacing * (1.0f + p.jitter * random.range(-1.0f, 1.0f)));
                }
            }

            // Two branches at the same height on the same side would grow into each other
            const int perWhorl = (TREE_SIDE_PLAY_PLANE == p.sideMode) ? std::min(2, std::max(1, p.perWhorl)) : std::max(1, p.perWhorl);
            const Ogre::Real angle = Ogre::Math::DegreesToRadians(p.angleDegree);
            int nextBranchId = 1;

            for (size_t w = 0; w < heights.size(); ++w)
            {
                const Ogre::Real h = heights[w];
                const Ogre::Real t = h / height;

                for (int b = 0; b < perWhorl; ++b)
                {
                    const Ogre::Real whorlOffset = Ogre::Math::TWO_PI * static_cast<Ogre::Real>(b) / static_cast<Ogre::Real>(perWhorl);
                    Ogre::Real azimuth = 0.0f;
                    Ogre::Real branchAngle = angle;
                    bool inPlayPlane = false;

                    switch (p.sideMode)
                    {
                    case TREE_SIDE_RANDOM:
                        azimuth = random.range(0.0f, Ogre::Math::TWO_PI);
                        branchAngle += Ogre::Math::DegreesToRadians(random.range(-5.0f, 5.0f));
                        break;
                    case TREE_SIDE_SPIRAL:
                        // Golden angle
                        azimuth = static_cast<Ogre::Real>(w) * 2.39996f + whorlOffset;
                        break;
                    case TREE_SIDE_PLAY_PLANE:
                        // +X or -X exactly, z stays 0
                        azimuth = (0 == ((w + static_cast<size_t>(b)) % 2)) ? 0.0f : Ogre::Math::PI;
                        inPlayPlane = true;
                        break;
                    case TREE_SIDE_ALTERNATE:
                    default:
                        azimuth = ((0 == (w % 2)) ? 0.0f : Ogre::Math::PI) + whorlOffset + random.range(-0.3f, 0.3f);
                        branchAngle += Ogre::Math::DegreesToRadians(random.range(-5.0f, 5.0f));
                        break;
                    }

                    const Ogre::Vector3 horizontal(std::cos(azimuth), 0.0f, std::sin(azimuth));
                    const Ogre::Vector3 direction = Ogre::Vector3::UNIT_Y * std::cos(branchAngle) + horizontal * std::sin(branchAngle);

                    const Ogre::Real branchLength = std::max(0.3f, p.length * (1.0f - p.lengthFalloff * t) * random.range(0.85f, 1.15f));
                    const Ogre::Real trunkR = trunkRadius(p, t);
                    const Ogre::Real branchRadius = std::min(trunkR * p.radiusFactor, trunkR * 0.9f);

                    // Z offset (Play Plane): the lean is done by the trunk surface plus a little, so the branch leaves the bark
                    // already leaning and the walkway runs along the offset plane
                    const Ogre::Real zOffset = (true == inPlayPlane) ? p.playPlaneZOffset : 0.0f;
                    const Ogre::Real zRamp = treeClamp(trunkR + 0.5f * std::abs(zOffset), 0.2f, 0.6f * branchLength);

                    // Starts on the trunk axis, the part inside the trunk is hidden
                    growLimb(p, random, trunkPoint(p, t), direction, branchLength, branchRadius, 1, inPlayPlane, nextBranchId, inPlayPlane, 0.0f, zOffset, zRamp, limbs);
                    ++nextBranchId;
                }
            }
        }

        // Appends one limb as a tube. 14 floats per vertex: position, normal, tangent (xyz + w), uv, uv1 = (sway weight, branch phase).
        void appendTube(const TreeParams& p, const TreeLimb& limb, std::vector<float>& vertices, std::vector<Ogre::uint32>& indices)
        {
            const size_t count = limb.points.size();
            if (count < 2)
            {
                return;
            }

            const int trunkSegments = std::max(4, static_cast<int>(std::floor(static_cast<Ogre::Real>(p.radialSegments) * p.detail + 0.5f)));
            int segments = trunkSegments;
            if (limb.level > 0)
            {
                // Thinner limbs, fewer corners
                const Ogre::Real ratio = std::sqrt(std::max(0.0f, limb.radii[0] / std::max(0.001f, p.radiusBottom)));
                segments = static_cast<int>(treeClamp(std::floor(static_cast<Ogre::Real>(trunkSegments) * ratio + 0.5f), 4.0f, static_cast<Ogre::Real>(trunkSegments)));
            }

            // Whole repeats around the limb, so there is no seam
            const Ogre::Real uRepeats = std::max(1.0f, std::floor(Ogre::Math::TWO_PI * limb.radii[0] * p.tilingU + 0.5f));

            // Tangents along the limb
            std::vector<Ogre::Vector3> tangents(count);
            for (size_t i = 0; i < count; ++i)
            {
                const Ogre::Vector3 forward = (i + 1 < count) ? limb.points[i + 1] : limb.points[i];
                const Ogre::Vector3 backward = (i > 0) ? limb.points[i - 1] : limb.points[i];
                Ogre::Vector3 t = forward - backward;
                if (t.squaredLength() < 1e-10f)
                {
                    t = (i > 0) ? tangents[i - 1] : Ogre::Vector3::UNIT_Y;
                }
                t.normalise();
                tangents[i] = t;
            }

            // Parallel transport frames, no twisting along the limb
            std::vector<Ogre::Vector3> normals(count);
            {
                const Ogre::Vector3 reference = (std::abs(tangents[0].y) < 0.9f) ? Ogre::Vector3::UNIT_Y : Ogre::Vector3::UNIT_X;
                Ogre::Vector3 n = reference - tangents[0] * reference.dotProduct(tangents[0]);
                n.normalise();
                normals[0] = n;
                for (size_t i = 1; i < count; ++i)
                {
                    const Ogre::Quaternion rotation = tangents[i - 1].getRotationTo(tangents[i]);
                    n = rotation * normals[i - 1];
                    n = n - tangents[i] * n.dotProduct(tangents[i]);
                    if (n.squaredLength() < 1e-10f)
                    {
                        n = normals[i - 1];
                    }
                    n.normalise();
                    normals[i] = n;
                }
            }

            const Ogre::uint32 baseIndex = static_cast<Ogre::uint32>(vertices.size() / 14);
            const Ogre::Real branchPhase = static_cast<Ogre::Real>(limb.branchId) * 2.39996f;
            const int ringSize = segments + 1;

            Ogre::Real arcLength = 0.0f;
            for (size_t i = 0; i < count; ++i)
            {
                if (i > 0)
                {
                    arcLength += limb.points[i].distance(limb.points[i - 1]);
                }

                const Ogre::Vector3& T = tangents[i];
                const Ogre::Vector3& N = normals[i];
                const Ogre::Vector3 B = T.crossProduct(N);
                const Ogre::Real r = limb.radii[i];

                // Radius slope along the limb tilts the normal, a cone is lit like a cone
                const size_t i0 = (i > 0) ? i - 1 : i;
                const size_t i1 = (i + 1 < count) ? i + 1 : i;
                const Ogre::Real ds = std::max(1e-5f, limb.points[i1].distance(limb.points[i0]));
                const Ogre::Real dr = (limb.radii[i1] - limb.radii[i0]) / ds;

                for (int j = 0; j <= segments; ++j)
                {
                    const Ogre::Real theta = Ogre::Math::TWO_PI * static_cast<Ogre::Real>(j) / static_cast<Ogre::Real>(segments);
                    const Ogre::Real c = std::cos(theta);
                    const Ogre::Real s = std::sin(theta);
                    const Ogre::Vector3 radial = N * c + B * s;
                    const Ogre::Vector3 position = limb.points[i] + radial * r;
                    Ogre::Vector3 normal = radial - T * dr;
                    normal.normalise();
                    // Around the limb, in +u. normal x tangent = +T = +v, so w = +1
                    Ogre::Vector3 tangentU = N * (-s) + B * c;
                    tangentU = tangentU - normal * tangentU.dotProduct(normal);
                    tangentU.normalise();

                    vertices.push_back(position.x);
                    vertices.push_back(position.y);
                    vertices.push_back(position.z);
                    vertices.push_back(normal.x);
                    vertices.push_back(normal.y);
                    vertices.push_back(normal.z);
                    vertices.push_back(tangentU.x);
                    vertices.push_back(tangentU.y);
                    vertices.push_back(tangentU.z);
                    vertices.push_back(1.0f);
                    vertices.push_back(uRepeats * static_cast<Ogre::Real>(j) / static_cast<Ogre::Real>(segments));
                    vertices.push_back(arcLength * p.tilingV);
                    vertices.push_back(limb.sway[i]);
                    vertices.push_back(branchPhase);
                }
            }

            for (size_t i = 0; i + 1 < count; ++i)
            {
                for (int j = 0; j < segments; ++j)
                {
                    const Ogre::uint32 a = baseIndex + static_cast<Ogre::uint32>(i * ringSize + j);
                    const Ogre::uint32 b = a + 1;
                    const Ogre::uint32 c = a + static_cast<Ogre::uint32>(ringSize);
                    const Ogre::uint32 d = c + 1;
                    indices.push_back(a);
                    indices.push_back(b);
                    indices.push_back(c);
                    indices.push_back(b);
                    indices.push_back(d);
                    indices.push_back(c);
                }
            }

            // Tip: one apex per corner, so the uv does not pinch into one texel
            const size_t last = count - 1;
            const Ogre::Vector3 apex = limb.points[last] + tangents[last] * (limb.radii[last] * 1.5f);
            const Ogre::uint32 lastRing = baseIndex + static_cast<Ogre::uint32>(last * ringSize);
            const Ogre::uint32 apexBase = static_cast<Ogre::uint32>(vertices.size() / 14);
            const Ogre::Vector3 apexTangent = normals[last];
            for (int j = 0; j < segments; ++j)
            {
                vertices.push_back(apex.x);
                vertices.push_back(apex.y);
                vertices.push_back(apex.z);
                vertices.push_back(tangents[last].x);
                vertices.push_back(tangents[last].y);
                vertices.push_back(tangents[last].z);
                vertices.push_back(apexTangent.x);
                vertices.push_back(apexTangent.y);
                vertices.push_back(apexTangent.z);
                vertices.push_back(1.0f);
                vertices.push_back(uRepeats * (static_cast<Ogre::Real>(j) + 0.5f) / static_cast<Ogre::Real>(segments));
                vertices.push_back((arcLength + limb.radii[last] * 1.5f) * p.tilingV);
                vertices.push_back(limb.sway[last]);
                vertices.push_back(branchPhase);

                indices.push_back(lastRing + static_cast<Ogre::uint32>(j));
                indices.push_back(lastRing + static_cast<Ogre::uint32>(j + 1));
                indices.push_back(apexBase + static_cast<Ogre::uint32>(j));
            }
        }

        Ogre::Real limbLength(const TreeLimb& limb)
        {
            Ogre::Real length = 0.0f;
            for (size_t i = 1; i < limb.points.size(); ++i)
            {
                length += limb.points[i].distance(limb.points[i - 1]);
            }
            return length;
        }

        // One leaf cluster: two crossed cards growing from 'anchor' along 'up'
        struct LeafCluster
        {
            Ogre::Vector3 anchor;
            Ogre::Vector3 up;
            Ogre::Vector3 across;
            Ogre::Real size;
            int branchId;
            // Sway weight of the branch at the anchor: the card moves with its branch
            Ogre::Real sway;
        };

        // Leaf clusters along the outer parts of the limbs. Own random sequence: leaf attributes never move a branch.
        void growLeaves(const TreeParams& p, const std::vector<TreeLimb>& limbs, std::vector<LeafCluster>& clusters)
        {
            if (p.leafDensity <= 0.0f || p.leafSize <= 0.0f)
            {
                return;
            }

            TreeRandom random(p.seed * 31 + 7919);

            int deepestLevel = 0;
            for (size_t i = 0; i < limbs.size(); ++i)
            {
                deepestLevel = std::max(deepestLevel, limbs[i].level);
            }

            for (size_t i = 0; i < limbs.size(); ++i)
            {
                const TreeLimb& limb = limbs[i];

                // Outermost limbs carry leaves from 'Leaf Start' on, all others only near their tip, the trunk a crown on top
                Ogre::Real uStart = 0.75f;
                if (0 == limb.level)
                {
                    uStart = 0.82f;
                }
                else if (limb.level == deepestLevel)
                {
                    uStart = p.leafStart;
                }
                // The inner part of a climbing branch stays free, it is the walkway
                if (true == limb.inPlayPlane)
                {
                    uStart = std::max(uStart, 0.6f);
                }

                const Ogre::Real length = limbLength(limb) * (1.0f - uStart);
                const int count = std::max(1, static_cast<int>(std::floor(length * p.leafDensity + 0.5f)));
                const Ogre::Real sizeScale = (0 == limb.level) ? 1.3f : 1.0f;

                for (int k = 0; k < count; ++k)
                {
                    const Ogre::Real u = treeClamp(uStart + (1.0f - uStart) * (static_cast<Ogre::Real>(k) + random.range(0.2f, 0.8f)) / static_cast<Ogre::Real>(count), 0.0f, 1.0f);

                    Ogre::Vector3 point;
                    Ogre::Vector3 direction;
                    Ogre::Real radius;
                    sampleLimb(limb, u, point, direction, radius);

                    Ogre::Vector3 side;
                    if (true == limb.playPlaneFamily)
                    {
                        side = Ogre::Vector3::UNIT_Y * random.range(0.2f, 1.0f) + Ogre::Vector3::NEGATIVE_UNIT_Z * random.range(0.0f, 0.8f) + Ogre::Vector3::UNIT_X * random.range(-0.5f, 0.5f);
                    }
                    else
                    {
                        const Ogre::Real roll = random.range(0.0f, Ogre::Math::TWO_PI);
                        Ogre::Vector3 n = direction.perpendicular();
                        n.normalise();
                        const Ogre::Vector3 b = direction.crossProduct(n);
                        side = n * std::cos(roll) + b * std::sin(roll);
                    }
                    side = side - direction * side.dotProduct(direction);
                    if (side.squaredLength() < 1e-6f)
                    {
                        side = Ogre::Vector3::UNIT_Y;
                    }
                    side.normalise();

                    LeafCluster cluster;
                    cluster.up = direction * 0.5f + side * 0.8f + Ogre::Vector3::UNIT_Y * 0.35f;
                    if (cluster.up.squaredLength() < 1e-6f)
                    {
                        cluster.up = Ogre::Vector3::UNIT_Y;
                    }
                    cluster.up.normalise();

                    // Card roll around its own up axis
                    const Ogre::Real cardRoll = random.range(0.0f, Ogre::Math::PI);
                    Ogre::Vector3 n = cluster.up.perpendicular();
                    n.normalise();
                    const Ogre::Vector3 b = cluster.up.crossProduct(n);
                    cluster.across = n * std::cos(cardRoll) + b * std::sin(cardRoll);

                    cluster.size = p.leafSize * sizeScale * random.range(0.8f, 1.2f);
                    // The stem of the texture starts a little inside the wood
                    cluster.anchor = point - cluster.up * (0.08f * cluster.size);
                    cluster.branchId = limb.branchId;
                    cluster.sway = limbSwayAt(limb, u);

                    clusters.push_back(cluster);
                }
            }
        }

        // 14 floats per leaf vertex: position, normal, tangent (xyz + w), uv, uv1 = (sway weight, branch phase).
        // uv.y is 1 at the anchor and 0 at the outer edge. The sway weight is the branch's weight at the anchor plus 1 - uv.y,
        // so the anchor moves with its branch and the edge flutters on top, as much as a grass blade.
        void appendLeafCards(const std::vector<LeafCluster>& clusters, std::vector<float>& vertices, std::vector<Ogre::uint32>& indices)
        {
            if (true == clusters.empty())
            {
                return;
            }

            // Leaves are lit like a soft ball around the middle of their branch, not like flat cards
            std::map<int, std::pair<Ogre::Vector3, int>> centres;
            for (size_t i = 0; i < clusters.size(); ++i)
            {
                std::pair<Ogre::Vector3, int>& entry = centres[clusters[i].branchId];
                entry.first += clusters[i].anchor + clusters[i].up * (clusters[i].size * 0.5f);
                entry.second += 1;
            }
            for (auto& entry : centres)
            {
                entry.second.first = entry.second.first * (1.0f / static_cast<Ogre::Real>(entry.second.second));
            }

            for (size_t i = 0; i < clusters.size(); ++i)
            {
                const LeafCluster& cluster = clusters[i];
                const Ogre::Vector3 centre = centres[cluster.branchId].first;
                const Ogre::Real branchId = static_cast<Ogre::Real>(cluster.branchId);
                const Ogre::Real branchPhase = branchId * 2.39996f;

                for (int card = 0; card < 2; ++card)
                {
                    Ogre::Vector3 across = (0 == card) ? cluster.across : cluster.up.crossProduct(cluster.across);
                    across.normalise();
                    const Ogre::Vector3 half = across * (cluster.size * 0.5f);
                    const Ogre::Vector3 top = cluster.up * cluster.size;

                    Ogre::Vector3 cardNormal = across.crossProduct(cluster.up);
                    cardNormal.normalise();

                    const Ogre::Vector3 positions[4] = {cluster.anchor - half, cluster.anchor + half, cluster.anchor - half + top, cluster.anchor + half + top};
                    const Ogre::Real us[4] = {0.0f, 1.0f, 0.0f, 1.0f};
                    const Ogre::Real vs[4] = {1.0f, 1.0f, 0.0f, 0.0f};

                    const Ogre::uint32 base = static_cast<Ogre::uint32>(vertices.size() / 14);

                    for (int k = 0; k < 4; ++k)
                    {
                        Ogre::Vector3 sphere = positions[k] - centre;
                        if (sphere.squaredLength() < 1e-6f)
                        {
                            sphere = Ogre::Vector3::UNIT_Y;
                        }
                        sphere.normalise();
                        const Ogre::Vector3 facing = (cardNormal.dotProduct(sphere) >= 0.0f) ? cardNormal : cardNormal * -1.0f;
                        Ogre::Vector3 normal = sphere * 0.65f + facing * 0.35f;
                        normal.normalise();

                        Ogre::Vector3 tangent = across - normal * across.dotProduct(normal);
                        if (tangent.squaredLength() < 1e-8f)
                        {
                            tangent = normal.perpendicular();
                        }
                        tangent.normalise();
                        // +v runs from the outer edge to the anchor, i.e. along -up
                        const Ogre::Real handedness = (normal.crossProduct(tangent).dotProduct(cluster.up) <= 0.0f) ? 1.0f : -1.0f;

                        vertices.push_back(positions[k].x);
                        vertices.push_back(positions[k].y);
                        vertices.push_back(positions[k].z);
                        vertices.push_back(normal.x);
                        vertices.push_back(normal.y);
                        vertices.push_back(normal.z);
                        vertices.push_back(tangent.x);
                        vertices.push_back(tangent.y);
                        vertices.push_back(tangent.z);
                        vertices.push_back(handedness);
                        vertices.push_back(us[k]);
                        vertices.push_back(vs[k]);
                        vertices.push_back(cluster.sway + (1.0f - vs[k]));
                        vertices.push_back(branchPhase);
                    }

                    indices.push_back(base + 0);
                    indices.push_back(base + 1);
                    indices.push_back(base + 2);
                    indices.push_back(base + 1);
                    indices.push_back(base + 3);
                    indices.push_back(base + 2);
                }
            }
        }

        // A walkable branch (Play Plane main branch) with its twigs and leaves, cut out of the static tree. Everything in tree
        // space; the component moves it into the space of the branch body (origin = pivot).
        struct WalkableCapsule
        {
            Ogre::Vector3 start;
            Ogre::Vector3 end;
            Ogre::Real radiusStart;
            Ogre::Real radiusEnd;
        };

        struct WalkableBranchGeometry
        {
            int branchId;
            // Where the branch leaves the trunk axis: the hinge
            Ogre::Vector3 pivot;
            Ogre::Real length;
            std::vector<float> barkVertices;
            std::vector<Ogre::uint32> barkIndices;
            std::vector<float> leafVertices;
            std::vector<Ogre::uint32> leafIndices;
            std::vector<WalkableCapsule> capsules;
        };

        // Collision of a walkable branch: one tapered capsule per segment, from where it leaves the trunk to the tip. The part
        // inside the trunk gets none, so nothing invisible blocks the way through the trunk.
        void buildWalkableCapsules(const TreeParams& p, const TreeLimb& limb, Ogre::Real minRadius, std::vector<WalkableCapsule>& capsules)
        {
            const Ogre::Real trunkR = trunkRadius(p, limb.points[0].y / std::max(0.001f, p.trunkHeight));
            for (size_t i = 0; i + 1 < limb.points.size(); ++i)
            {
                const Ogre::Vector3 a = limb.points[i];
                const Ogre::Vector3 b = limb.points[i + 1];
                // Measured in the plane of the game: with a Play Plane Z Offset the lean towards the walkway must not add up
                const Ogre::Vector3 fromAxis = b - limb.points[0];
                if (std::sqrt(fromAxis.x * fromAxis.x + fromAxis.y * fromAxis.y) < trunkR * 0.8f)
                {
                    continue;
                }

                WalkableCapsule capsule;
                capsule.start = a;
                capsule.end = b;
                capsule.radiusStart = std::max(minRadius, limb.radii[i]);
                capsule.radiusEnd = std::max(minRadius, limb.radii[i + 1]);
                capsules.push_back(capsule);
            }
        }

        void generateTreeGeometry(const TreeParams& p, Ogre::Real walkableMinRadius, std::vector<float>& barkVertices, std::vector<Ogre::uint32>& barkIndices, std::vector<float>& leafVertices, std::vector<Ogre::uint32>& leafIndices,
            std::vector<WalkableBranchGeometry>* walkables)
        {
            barkVertices.clear();
            barkIndices.clear();
            leafVertices.clear();
            leafIndices.clear();
            if (nullptr != walkables)
            {
                walkables->clear();
            }

            if (p.trunkHeight <= 0.0f)
            {
                return;
            }

            std::vector<TreeLimb> limbs;
            growTree(p, limbs);

            // branchId -> index in walkables
            std::map<int, size_t> walkableIndex;
            if (nullptr != walkables)
            {
                for (size_t i = 0; i < limbs.size(); ++i)
                {
                    if (1 == limbs[i].level && true == limbs[i].inPlayPlane)
                    {
                        WalkableBranchGeometry geometry;
                        geometry.branchId = limbs[i].branchId;
                        geometry.pivot = limbs[i].points[0];
                        geometry.length = limbLength(limbs[i]);
                        buildWalkableCapsules(p, limbs[i], walkableMinRadius, geometry.capsules);
                        walkableIndex[geometry.branchId] = walkables->size();
                        walkables->push_back(geometry);
                    }
                }
            }

            for (size_t i = 0; i < limbs.size(); ++i)
            {
                auto it = walkableIndex.find(limbs[i].branchId);
                if (it != walkableIndex.end())
                {
                    WalkableBranchGeometry& geometry = (*walkables)[it->second];
                    appendTube(p, limbs[i], geometry.barkVertices, geometry.barkIndices);
                }
                else
                {
                    appendTube(p, limbs[i], barkVertices, barkIndices);
                }
            }

            std::vector<LeafCluster> clusters;
            growLeaves(p, limbs, clusters);

            if (true == walkableIndex.empty())
            {
                appendLeafCards(clusters, leafVertices, leafIndices);
                return;
            }

            std::vector<LeafCluster> staticClusters;
            std::vector<std::vector<LeafCluster>> walkableClusters(walkables->size());
            for (size_t i = 0; i < clusters.size(); ++i)
            {
                auto it = walkableIndex.find(clusters[i].branchId);
                if (it != walkableIndex.end())
                {
                    walkableClusters[it->second].push_back(clusters[i]);
                }
                else
                {
                    staticClusters.push_back(clusters[i]);
                }
            }

            appendLeafCards(staticClusters, leafVertices, leafIndices);
            for (size_t w = 0; w < walkables->size(); ++w)
            {
                appendLeafCards(walkableClusters[w], (*walkables)[w].leafVertices, (*walkables)[w].leafIndices);
            }
        }
    } // namespace
    // ---- TREE GENERATOR END ----

    namespace
    {
        const Ogre::String SIDE_MODE_RANDOM = "Random";
        const Ogre::String SIDE_MODE_ALTERNATE = "Alternate";
        const Ogre::String SIDE_MODE_SPIRAL = "Spiral";
        const Ogre::String SIDE_MODE_PLAY_PLANE = "Play Plane";

        // Vertex layout of bark and leaves: position, normal, tangent (xyz + handedness), uv, uv1 = (sway weight, branch phase)
        void fillTreeVertexElements(Ogre::VertexElement2Vec& vertexElements)
        {
            vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_POSITION));
            vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_NORMAL));
            vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT4, Ogre::VES_TANGENT));
            vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT2, Ogre::VES_TEXTURE_COORDINATES));
            vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT2, Ogre::VES_TEXTURE_COORDINATES));
        }

        // Tells the Wind HLMS to take the sway weight from uv1.x instead of 1 - uv.y. Must be set BEFORE setDatablock,
        // the shader hash is computed there. A PBS datablock ignores it.
        void markTreeSwaySubItems(Ogre::Item* item)
        {
            if (nullptr == item)
            {
                return;
            }
            for (size_t i = 0; i < item->getNumSubItems(); ++i)
            {
                item->getSubItem(i)->setCustomParameter(HlmsWind::SwayWeightFromUv1CustomParameter, Ogre::Vector4::ZERO);
            }
        }

        // Room for the wind in the bounds, so a swaying tree is not culled while it leans out of its resting box
        Ogre::Vector3 treeSwayPad(Ogre::Real branchSway)
        {
            const Ogre::Real sway = std::max(0.0f, branchSway);
            return Ogre::Vector3(1.0f + sway, 0.5f + 0.5f * sway, 1.0f + sway);
        }

        // Manual mesh with one submesh from a packed vertex buffer, 14 floats per vertex (fillTreeVertexElements).
        // 'pad' widens the bounds for the sway. Render thread only.
        Ogre::MeshPtr createPackedTreeMesh(const Ogre::String& meshName, const std::vector<float>& vertices, const std::vector<Ogre::uint32>& indices, const Ogre::Vector3& pad)
        {
            const size_t floatsPerVertex = 14;
            const size_t numVerts = vertices.size() / floatsPerVertex;
            if (0 == numVerts || true == indices.empty())
            {
                return Ogre::MeshPtr();
            }

            const Ogre::String groupName = Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME;
            {
                Ogre::MeshPtr existing = Ogre::MeshManager::getSingleton().getByName(meshName, groupName);
                if (false == existing.isNull())
                {
                    Ogre::MeshManager::getSingleton().remove(existing->getHandle());
                }
            }

            Ogre::VaoManager* vaoManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getVaoManager();

            Ogre::VertexElement2Vec vertexElements;
            fillTreeVertexElements(vertexElements);

            Ogre::Vector3 minBounds(std::numeric_limits<float>::max());
            Ogre::Vector3 maxBounds(std::numeric_limits<float>::lowest());
            for (size_t i = 0; i < numVerts; ++i)
            {
                const Ogre::Vector3 position(vertices[i * floatsPerVertex + 0], vertices[i * floatsPerVertex + 1], vertices[i * floatsPerVertex + 2]);
                minBounds.makeFloor(position);
                maxBounds.makeCeil(position);
            }
            minBounds -= pad;
            maxBounds += pad;

            const size_t vertexDataSize = numVerts * floatsPerVertex * sizeof(float);
            float* vertexData = reinterpret_cast<float*>(OGRE_MALLOC_SIMD(vertexDataSize, Ogre::MEMCATEGORY_GEOMETRY));
            memcpy(vertexData, vertices.data(), vertexDataSize);

            Ogre::VertexBufferPacked* vertexBuffer = nullptr;
            try
            {
                vertexBuffer = vaoManager->createVertexBuffer(vertexElements, numVerts, Ogre::BT_IMMUTABLE, vertexData, true);
            }
            catch (Ogre::Exception& e)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralTreeComponent] Vertex buffer creation failed: " + e.getDescription());
                return Ogre::MeshPtr();
            }

            const size_t indexDataSize = indices.size() * sizeof(Ogre::uint32);
            Ogre::uint32* indexData = reinterpret_cast<Ogre::uint32*>(OGRE_MALLOC_SIMD(indexDataSize, Ogre::MEMCATEGORY_GEOMETRY));
            memcpy(indexData, indices.data(), indexDataSize);

            Ogre::IndexBufferPacked* indexBuffer = vaoManager->createIndexBuffer(Ogre::IndexBufferPacked::IT_32BIT, indices.size(), Ogre::BT_IMMUTABLE, indexData, true);

            Ogre::VertexBufferPackedVec vertexBuffers;
            vertexBuffers.push_back(vertexBuffer);

            Ogre::VertexArrayObject* vao = vaoManager->createVertexArrayObject(vertexBuffers, indexBuffer, Ogre::OT_TRIANGLE_LIST);

            Ogre::MeshPtr mesh = Ogre::MeshManager::getSingleton().createManual(meshName, groupName, &NOWA::gDummyMeshLoader);
            Ogre::SubMesh* subMesh = mesh->createSubMesh();
            subMesh->mVao[Ogre::VpNormal].push_back(vao);
            subMesh->mVao[Ogre::VpShadow].push_back(vao);

            Ogre::Aabb bounds;
            bounds.setExtents(minBounds, maxBounds);
            mesh->_setBounds(bounds, false);
            mesh->_setBoundingSphereRadius(bounds.getRadius());

            return mesh;
        }

        // name + "Swaying" in the Wind HLMS first, then the plain datablock. The same for bark and leaves.
        Ogre::HlmsDatablock* findSwayingDatablock(const Ogre::String& datablockName)
        {
            if (true == datablockName.empty())
            {
                return nullptr;
            }
            Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingleton().getHlmsManager();
            Ogre::Hlms* hlmsWind = hlmsManager->getHlms(Ogre::HLMS_USER0);
            if (nullptr != hlmsWind)
            {
                Ogre::HlmsDatablock* swaying = hlmsWind->getDatablock(datablockName + "Swaying");
                if (nullptr != swaying)
                {
                    return swaying;
                }
            }
            return hlmsManager->getDatablockNoDefault(datablockName);
        }

        // Whether the datablock has a 'Swaying' Wind variant, i.e. the bark really sways
        bool hasSwayingDatablock(const Ogre::String& datablockName)
        {
            if (true == datablockName.empty())
            {
                return false;
            }
            Ogre::Hlms* hlmsWind = Ogre::Root::getSingleton().getHlmsManager()->getHlms(Ogre::HLMS_USER0);
            return nullptr != hlmsWind && nullptr != hlmsWind->getDatablock(datablockName + "Swaying");
        }

        // Moves packed vertices into branch space: position minus pivot (normals and tangents keep the tree orientation)
        void moveVerticesToPivot(std::vector<float>& vertices, size_t floatsPerVertex, const Ogre::Vector3& pivot)
        {
            for (size_t i = 0; i + floatsPerVertex <= vertices.size(); i += floatsPerVertex)
            {
                vertices[i + 0] -= pivot.x;
                vertices[i + 1] -= pivot.y;
                vertices[i + 2] -= pivot.z;
            }
        }

        // Copies the value of one Variant into another of the same type
        void copyTreeVariant(Variant* destination, Variant* source)
        {
            switch (source->getType())
            {
            case Variant::VAR_BOOL:
                destination->setValue(source->getBool());
                break;
            case Variant::VAR_INT:
                destination->setValue(source->getInt());
                break;
            case Variant::VAR_REAL:
                destination->setValue(source->getReal());
                break;
            case Variant::VAR_VEC2:
                destination->setValue(source->getVector2());
                break;
            case Variant::VAR_LIST:
                destination->setListSelectedValue(source->getListSelectedValue());
                break;
            case Variant::VAR_STRING:
            default:
                destination->setValue(source->getString());
                break;
            }
        }
    } // namespace

    ProceduralTreeComponent::ProceduralTreeComponent() :
        GameObjectComponent(),
        name("ProceduralTreeComponent"),
        activated(new Variant(ProceduralTreeComponent::AttrActivated(), true, this->attributes)),
        seed(new Variant(ProceduralTreeComponent::AttrSeed(), 1337, this->attributes)),
        trunkHeight(new Variant(ProceduralTreeComponent::AttrTrunkHeight(), 10.0f, this->attributes)),
        trunkRadiusBottom(new Variant(ProceduralTreeComponent::AttrTrunkRadiusBottom(), 0.45f, this->attributes)),
        trunkRadiusTop(new Variant(ProceduralTreeComponent::AttrTrunkRadiusTop(), 0.12f, this->attributes)),
        trunkBend(new Variant(ProceduralTreeComponent::AttrTrunkBend(), 0.08f, this->attributes)),
        trunkNoise(new Variant(ProceduralTreeComponent::AttrTrunkNoise(), 0.15f, this->attributes)),
        rootFlare(new Variant(ProceduralTreeComponent::AttrRootFlare(), 1.5f, this->attributes)),
        branchCount(new Variant(ProceduralTreeComponent::AttrBranchCount(), 0, this->attributes)),
        branchSpacing(new Variant(ProceduralTreeComponent::AttrBranchSpacing(), 1.4f, this->attributes)),
        spacingJitter(new Variant(ProceduralTreeComponent::AttrSpacingJitter(), 0.4f, this->attributes)),
        branchStartHeight(new Variant(ProceduralTreeComponent::AttrBranchStartHeight(), 2.5f, this->attributes)),
        branchesPerWhorl(new Variant(ProceduralTreeComponent::AttrBranchesPerWhorl(), 1, this->attributes)),
        sideMode(new Variant(ProceduralTreeComponent::AttrSideMode(), std::vector<Ogre::String>{SIDE_MODE_RANDOM, SIDE_MODE_ALTERNATE, SIDE_MODE_SPIRAL, SIDE_MODE_PLAY_PLANE}, this->attributes)),
        branchAngle(new Variant(ProceduralTreeComponent::AttrBranchAngle(), 65.0f, this->attributes)),
        branchLength(new Variant(ProceduralTreeComponent::AttrBranchLength(), 4.0f, this->attributes)),
        lengthFalloff(new Variant(ProceduralTreeComponent::AttrLengthFalloff(), 0.6f, this->attributes)),
        branchDroop(new Variant(ProceduralTreeComponent::AttrBranchDroop(), 0.15f, this->attributes)),
        branchRadiusFactor(new Variant(ProceduralTreeComponent::AttrBranchRadiusFactor(), 0.45f, this->attributes)),
        branchLevels(new Variant(ProceduralTreeComponent::AttrBranchLevels(), 2, this->attributes)),
        twigsPerBranch(new Variant(ProceduralTreeComponent::AttrTwigsPerBranch(), 3, this->attributes)),
        barkDatablock(new Variant(ProceduralTreeComponent::AttrBarkDatablock(), Ogre::String("TreeBark"), this->attributes)),
        barkUVTiling(new Variant(ProceduralTreeComponent::AttrBarkUVTiling(), Ogre::Vector2(1.0f, 1.0f), this->attributes)),
        radialSegments(new Variant(ProceduralTreeComponent::AttrRadialSegments(), 12, this->attributes)),
        detail(new Variant(ProceduralTreeComponent::AttrDetail(), 1.0f, this->attributes)),
        barkShadows(new Variant(ProceduralTreeComponent::AttrBarkShadows(), true, this->attributes)),
        leafDatablock(new Variant(ProceduralTreeComponent::AttrLeafDatablock(), Ogre::String("TreeLeaves"), this->attributes)),
        leafSize(new Variant(ProceduralTreeComponent::AttrLeafSize(), 1.4f, this->attributes)),
        leafDensity(new Variant(ProceduralTreeComponent::AttrLeafDensity(), 3.0f, this->attributes)),
        leafStart(new Variant(ProceduralTreeComponent::AttrLeafStart(), 0.4f, this->attributes)),
        leafShadows(new Variant(ProceduralTreeComponent::AttrLeafShadows(), false, this->attributes)),
        branchSway(new Variant(ProceduralTreeComponent::AttrBranchSway(), 1.0f, this->attributes)),
        walkableBranches(new Variant(ProceduralTreeComponent::AttrWalkableBranches(), false, this->attributes)),
        branchMass(new Variant(ProceduralTreeComponent::AttrBranchMass(), 100.0f, this->attributes)),
        branchSpring(new Variant(ProceduralTreeComponent::AttrBranchSpring(), 40.0f, this->attributes)),
        branchDamper(new Variant(ProceduralTreeComponent::AttrBranchDamper(), 5.0f, this->attributes)),
        branchMaxBend(new Variant(ProceduralTreeComponent::AttrBranchMaxBend(), 15.0f, this->attributes)),
        branchMinThickness(new Variant(ProceduralTreeComponent::AttrBranchMinThickness(), 0.1f, this->attributes)),
        playPlaneZOffset(new Variant(ProceduralTreeComponent::AttrPlayPlaneZOffset(), 0.0f, this->attributes)),
        barkTriangleCount(0),
        leafTriangleCount(0),
        treeItem(nullptr),
        leafItem(nullptr),
        simulating(false)
    {
        this->sideMode->setListSelectedValue(SIDE_MODE_ALTERNATE);

        this->seed->setDescription("Picks the layout. The same seed and the same attributes always give the same tree on every machine.");

        this->trunkHeight->setDescription("Height of the trunk in meters, along local +Y from the node.");
        this->trunkHeight->setConstraints(0.5f, 500.0f);

        this->trunkRadiusBottom->setDescription("Trunk radius at the foot in meters, before the root flare.");
        this->trunkRadiusBottom->setConstraints(0.01f, 50.0f);

        this->trunkRadiusTop->setDescription("Trunk radius at the top in meters.");
        this->trunkRadiusTop->setConstraints(0.005f, 50.0f);

        this->trunkBend->setDescription("How far the trunk bends sideways, as a fraction of its height. 0 = straight.");
        this->trunkBend->setConstraints(0.0f, 0.5f);

        this->trunkNoise->setDescription("Bumps in the trunk thickness, 0 = smooth.");
        this->trunkNoise->setConstraints(0.0f, 0.5f);

        this->rootFlare->setDescription("The foot of the trunk is this many times thicker, fading out over the lowest tenth. 1 = none.");
        this->rootFlare->setConstraints(1.0f, 4.0f);

        this->branchCount->setDescription("Exactly this many branches, evenly spread between 'Branch Start Height' and the top. 0 = one every 'Branch Spacing' meters, the count follows by chance.");
        this->branchCount->setConstraints(0, 512);

        this->branchSpacing->setDescription("Meters between two branches (or whorls) along the trunk, when 'Branch Count' is 0.");
        this->branchSpacing->setConstraints(0.2f, 100.0f);

        this->spacingJitter->setDescription("Randomises each gap between branches, 0 = regular, 1 = from almost nothing to twice the spacing.");
        this->spacingJitter->setConstraints(0.0f, 1.0f);

        this->branchStartHeight->setDescription("No branches below this height in meters.");
        this->branchStartHeight->setConstraints(0.0f, 500.0f);

        this->branchesPerWhorl->setDescription("Branches growing at the same height, spread around the trunk. Play Plane uses at most 2 (left and right).");
        this->branchesPerWhorl->setConstraints(1, 8);

        this->sideMode->setDescription("To which side the branches grow.\n"
                                       "Random: any side.\n"
                                       "Alternate: left and right in turn, a little scattered.\n"
                                       "Spiral: golden angle around the trunk, like real trees.\n"
                                       "Play Plane: exactly left and right in the plane of the game - the climbing tree.");

        this->branchAngle->setDescription("Degrees between trunk and branch, 90 = horizontal, 45 = steeply up.");
        this->branchAngle->setConstraints(5.0f, 120.0f);

        this->branchLength->setDescription("Length of the lowest branches in meters.");
        this->branchLength->setConstraints(0.1f, 200.0f);

        this->lengthFalloff->setDescription("How much shorter the branches get towards the top, 0 = all equal, 0.6 = top branches 40 % of the lowest.");
        this->lengthFalloff->setConstraints(0.0f, 1.0f);

        this->branchDroop->setDescription("How far a branch bends down at its tip, as a fraction of its length.");
        this->branchDroop->setConstraints(-1.0f, 1.0f);

        this->branchRadiusFactor->setDescription("Branch thickness compared to the trunk at the height where it grows.");
        this->branchRadiusFactor->setConstraints(0.05f, 0.9f);

        this->branchLevels->setDescription("0 = trunk only, 1 = branches, 2 = branches with twigs, 3 = twigs with twigs.");
        this->branchLevels->setConstraints(0, 3);

        this->twigsPerBranch->setDescription("Twigs on each branch. Twigs on twigs get half as many.");
        this->twigsPerBranch->setConstraints(0, 16);

        this->barkDatablock->setDescription("PBS datablock of trunk and branches, e.g. TreeBark. If the Wind HLMS has a datablock of the same name plus 'Swaying' (TreeBarkSwaying), that one is used and the branches sway, see Branch Sway.");

        this->barkUVTiling->setDescription("Texture repeats per meter around (x) and along (y) the wood. Around a limb it is rounded to whole repeats, so there is no seam.");

        this->radialSegments->setDescription("Corners of the trunk ring. Branches get fewer, depending on their thickness.");
        this->radialSegments->setConstraints(4, 64);

        this->detail->setDescription("Scales rings and corners: 0.3 for trees far in the background, 1 normal, 2 close-ups.");
        this->detail->setConstraints(0.1f, 4.0f);

        this->barkShadows->setDescription("Whether trunk and branches cast shadows.");

        this->leafDatablock->setDescription("Datablock of the leaf cluster cards, e.g. TreeLeaves. If the Wind HLMS has a datablock of the same name plus 'Swaying' "
                                            "(TreeLeavesSwaying), that one is used and the leaves sway with the WindComponent. Empty = no leaves.");

        this->leafSize->setDescription("Edge length of one leaf cluster card in meters. The crown on top of the trunk gets 30 % bigger cards.");
        this->leafSize->setConstraints(0.05f, 50.0f);

        this->leafDensity->setDescription("Leaf clusters per meter of the leafy part of a limb. 0 = no leaves. Every cluster is two crossed cards (4 triangles).");
        this->leafDensity->setConstraints(0.0f, 20.0f);

        this->leafStart->setDescription("Where the leaves start on the outermost limbs, as a fraction of their length: 0 = from the base, 0.4 = the outer 60 %. "
                                        "Other limbs only carry leaves on their outer quarter; climbing branches (Play Plane) keep their inner 60 % free as walkway.");
        this->leafStart->setConstraints(0.0f, 0.95f);

        this->leafShadows->setDescription("Whether the leaves cast shadows. Off by default: hundreds of alpha tested cards in the shadow maps cost the most of the whole tree.");

        this->branchSway->setDescription("How much the branches sway in the wind, 1 = the tips move about like a grass blade, 0 = rigid. Needs a WindComponent and "
                                         "the Wind datablock '<Bark Datablock>Swaying' (TreeBarkSwaying); the trunk always stands still and the leaves move with their branch. "
                                         "Walkable branches stay rigid, the physics moves them.");
        this->branchSway->setConstraints(0.0f, 10.0f);

        this->walkableBranches->setDescription("Side Mode 'Play Plane' only. At simulation start every main branch (with twigs and leaves) becomes a dynamic body with capsule collision, "
                                               "hinged to the trunk around the z axis with a spring: the player and enemies stand on it and it gives a little under them. "
                                               "The bodies use this GameObject's Category (e.g. 'Branch'): add PhysicsMaterialComponents Branch/Player and Branch/Enemy with ContactBehavior "
                                               "'Carrier' and make Branch/Branch not collideable. In the editor the branches stay part of the tree.");

        this->branchMass->setDescription("Mass of one walkable branch in kg. The spring works on the acceleration, so a heavier branch bends less under the same rider.");
        this->branchMass->setConstraints(1.0f, 100000.0f);

        this->branchSpring->setDescription("Spring of the branch hinge (angular acceleration per radian). Higher = stiffer and a faster swing.");
        this->branchSpring->setConstraints(0.0f, 100000.0f);

        this->branchDamper->setDescription("Damper of the branch hinge. Low = the branch swings on for a while, about 2 * sqrt(Spring) = no swing at all.");
        this->branchDamper->setConstraints(0.0f, 100000.0f);

        this->branchMaxBend->setDescription("Hinge limit in degrees, up and down.");
        this->branchMaxBend->setConstraints(0.0f, 89.0f);

        this->branchMinThickness->setDescription("Minimum collision radius of a walkable branch in meters, so the thin outer part can still be stood on.");
        this->branchMinThickness->setConstraints(0.01f, 10.0f);

        this->playPlaneZOffset->setDescription("Side Mode 'Play Plane' only. The main branches lean in z right at the trunk and then run along trunk z + this offset "
                                               "(tree space, meters). E.g. tree at z -8, offset 1: the branches (and their collision) lie at z -7, the trunk stays behind the player. "
                                               "Should be larger than the trunk radius at the player's height. 0 = branches in the trunk plane.");
        this->playPlaneZOffset->setConstraints(-20.0f, 20.0f);

        // Order of the scene file
        this->registerTreeAttribute(this->activated, "12");
        this->registerTreeAttribute(this->seed, "2");
        this->registerTreeAttribute(this->trunkHeight, "6");
        this->registerTreeAttribute(this->trunkRadiusBottom, "6");
        this->registerTreeAttribute(this->trunkRadiusTop, "6");
        this->registerTreeAttribute(this->trunkBend, "6");
        this->registerTreeAttribute(this->trunkNoise, "6");
        this->registerTreeAttribute(this->rootFlare, "6");
        this->registerTreeAttribute(this->branchCount, "2");
        this->registerTreeAttribute(this->branchSpacing, "6");
        this->registerTreeAttribute(this->spacingJitter, "6");
        this->registerTreeAttribute(this->branchStartHeight, "6");
        this->registerTreeAttribute(this->branchesPerWhorl, "2");
        this->registerTreeAttribute(this->sideMode, "7");
        this->registerTreeAttribute(this->branchAngle, "6");
        this->registerTreeAttribute(this->branchLength, "6");
        this->registerTreeAttribute(this->lengthFalloff, "6");
        this->registerTreeAttribute(this->branchDroop, "6");
        this->registerTreeAttribute(this->branchRadiusFactor, "6");
        this->registerTreeAttribute(this->branchLevels, "2");
        this->registerTreeAttribute(this->twigsPerBranch, "2");
        this->registerTreeAttribute(this->barkDatablock, "7");
        this->registerTreeAttribute(this->barkUVTiling, "8");
        this->registerTreeAttribute(this->radialSegments, "2");
        this->registerTreeAttribute(this->detail, "6");
        this->registerTreeAttribute(this->barkShadows, "12");
        this->registerTreeAttribute(this->leafDatablock, "7");
        this->registerTreeAttribute(this->leafSize, "6");
        this->registerTreeAttribute(this->leafDensity, "6");
        this->registerTreeAttribute(this->leafStart, "6");
        this->registerTreeAttribute(this->leafShadows, "12");
        this->registerTreeAttribute(this->branchSway, "6");
        this->registerTreeAttribute(this->walkableBranches, "12");
        this->registerTreeAttribute(this->branchMass, "6");
        this->registerTreeAttribute(this->branchSpring, "6");
        this->registerTreeAttribute(this->branchDamper, "6");
        this->registerTreeAttribute(this->branchMaxBend, "6");
        this->registerTreeAttribute(this->branchMinThickness, "6");
        this->registerTreeAttribute(this->playPlaneZOffset, "6");
    }

    ProceduralTreeComponent::~ProceduralTreeComponent()
    {
    }

    void ProceduralTreeComponent::registerTreeAttribute(Variant* variant, const char* xmlType)
    {
        this->treeAttributes.emplace_back(variant, Ogre::String(xmlType));
    }

    void ProceduralTreeComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<ProceduralTreeComponent>(ProceduralTreeComponent::getStaticClassId(), ProceduralTreeComponent::getStaticClassName());
    }

    void ProceduralTreeComponent::initialise()
    {
    }

    void ProceduralTreeComponent::shutdown()
    {
    }

    void ProceduralTreeComponent::uninstall()
    {
    }

    const Ogre::String& ProceduralTreeComponent::getName() const
    {
        return this->name;
    }

    void ProceduralTreeComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool ProceduralTreeComponent::canStaticAddComponent(GameObject* gameObject)
    {
        return false;
    }

    bool ProceduralTreeComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        // In order, like the explicit if chains of the other components: an attribute may be missing (older scene),
        // but nothing before the last one read is accepted again, so the 'Activated' of a following component is not
        // taken for this one.
        size_t nextIndex = 0;
        while (nullptr != propertyElement && nextIndex < this->treeAttributes.size())
        {
            const Ogre::String attributeName = XMLConverter::getAttrib(propertyElement, "name");

            size_t foundIndex = this->treeAttributes.size();
            for (size_t i = nextIndex; i < this->treeAttributes.size(); ++i)
            {
                if (this->treeAttributes[i].first->getName() == attributeName)
                {
                    foundIndex = i;
                    break;
                }
            }

            if (foundIndex == this->treeAttributes.size())
            {
                break;
            }

            Variant* variant = this->treeAttributes[foundIndex].first;
            switch (variant->getType())
            {
            case Variant::VAR_BOOL:
                variant->setValue(XMLConverter::getAttribBool(propertyElement, "data", variant->getBool()));
                break;
            case Variant::VAR_INT:
                variant->setValue(XMLConverter::getAttribInt(propertyElement, "data", variant->getInt()));
                break;
            case Variant::VAR_REAL:
                variant->setValue(XMLConverter::getAttribReal(propertyElement, "data", variant->getReal()));
                break;
            case Variant::VAR_VEC2:
                variant->setValue(XMLConverter::getAttribVector2(propertyElement, "data", variant->getVector2()));
                break;
            case Variant::VAR_LIST:
                variant->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data"));
                break;
            case Variant::VAR_STRING:
            default:
                variant->setValue(XMLConverter::getAttrib(propertyElement, "data", ""));
                break;
            }

            nextIndex = foundIndex + 1;
            propertyElement = propertyElement->next_sibling("property");
        }

        return true;
    }

    void ProceduralTreeComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        GameObjectComponent::writeXML(propertiesXML, doc);

        // Attributes only, the geometry is a pure function of them plus Seed
        for (const auto& entry : this->treeAttributes)
        {
            Variant* variant = entry.first;

            char* data = nullptr;
            switch (variant->getType())
            {
            case Variant::VAR_BOOL:
                data = XMLConverter::ConvertString(doc, variant->getBool());
                break;
            case Variant::VAR_INT:
                data = XMLConverter::ConvertString(doc, variant->getInt());
                break;
            case Variant::VAR_REAL:
                data = XMLConverter::ConvertString(doc, variant->getReal());
                break;
            case Variant::VAR_VEC2:
                data = XMLConverter::ConvertString(doc, variant->getVector2());
                break;
            case Variant::VAR_LIST:
                data = XMLConverter::ConvertString(doc, variant->getListSelectedValue());
                break;
            case Variant::VAR_STRING:
            default:
                data = XMLConverter::ConvertString(doc, variant->getString());
                break;
            }

            xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", doc.allocate_string(entry.second.c_str())));
            propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(variant->getName().c_str())));
            propertyXML->append_attribute(doc.allocate_attribute("data", data));
            propertiesXML->append_node(propertyXML);
        }
    }

    GameObjectCompPtr ProceduralTreeComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        ProceduralTreeComponentPtr clonedCompPtr(boost::make_shared<ProceduralTreeComponent>());

        clonedCompPtr->setOwner(clonedGameObjectPtr);

        // Straight onto the Variants, not through the setters: a setter rebuilds against a GameObject that is not
        // initialised yet. The single build happens in postInit.
        for (size_t i = 0; i < this->treeAttributes.size() && i < clonedCompPtr->treeAttributes.size(); ++i)
        {
            copyTreeVariant(clonedCompPtr->treeAttributes[i].first, this->treeAttributes[i].first);
        }

        clonedGameObjectPtr->addComponent(clonedCompPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));

        return clonedCompPtr;
    }

    bool ProceduralTreeComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralTreeComponent] Init tree for game object: " + this->gameObjectPtr->getName());

        this->regenerate();

        return true;
    }

    bool ProceduralTreeComponent::connect(void)
    {
        this->simulating = true;

        // The walkable branches are cut out of the tree and become bodies only while the simulation runs
        if (true == this->walkableBranches->getBool() && SIDE_MODE_PLAY_PLANE == this->sideMode->getListSelectedValue())
        {
            this->regenerate();
        }
        return true;
    }

    bool ProceduralTreeComponent::disconnect(void)
    {
        this->simulating = false;

        if (false == this->walkableBranchList.empty())
        {
            // Bodies away, branches back into the tree
            this->regenerate();
        }
        return true;
    }

    void ProceduralTreeComponent::onRemoveComponent(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralTreeComponent] Removing tree for game object: " + this->gameObjectPtr->getName());

        this->destroyTreeMesh();

        GameObjectComponent::onRemoveComponent();
    }

    void ProceduralTreeComponent::update(Ogre::Real dt, bool notSimulating)
    {
    }

    void ProceduralTreeComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        const Ogre::String& attributeName = attribute->getName();

        if (ProceduralTreeComponent::AttrActivated() == attributeName)
        {
            this->setActivated(attribute->getBool());
        }
        else if (ProceduralTreeComponent::AttrBarkDatablock() == attributeName)
        {
            this->setBarkDatablock(attribute->getString());
        }
        else if (ProceduralTreeComponent::AttrBarkShadows() == attributeName)
        {
            this->setBarkShadows(attribute->getBool());
        }
        else if (ProceduralTreeComponent::AttrLeafDatablock() == attributeName)
        {
            // Rebuild: an empty name removes the leaves, a name on an empty tree adds them
            this->leafDatablock->setValue(attribute->getString());
            this->regenerate();
        }
        else if (ProceduralTreeComponent::AttrLeafShadows() == attributeName)
        {
            this->setLeafShadows(attribute->getBool());
        }
        else
        {
            // Every other attribute changes the shape
            for (const auto& entry : this->treeAttributes)
            {
                if (entry.first->getName() == attributeName)
                {
                    if (entry.first != attribute)
                    {
                        copyTreeVariant(entry.first, attribute);
                    }
                    this->regenerate();
                    break;
                }
            }
        }
    }

    void ProceduralTreeComponent::buildGeometry(void)
    {
        TreeParams p;
        p.seed = this->seed->getInt();
        p.trunkHeight = this->trunkHeight->getReal();
        p.radiusBottom = this->trunkRadiusBottom->getReal();
        p.radiusTop = this->trunkRadiusTop->getReal();
        p.bend = this->trunkBend->getReal();
        p.noise = this->trunkNoise->getReal();
        p.rootFlare = this->rootFlare->getReal();
        p.branchCount = this->branchCount->getInt();
        p.spacing = this->branchSpacing->getReal();
        p.jitter = this->spacingJitter->getReal();
        p.startHeight = this->branchStartHeight->getReal();
        p.perWhorl = this->branchesPerWhorl->getInt();

        const Ogre::String mode = this->sideMode->getListSelectedValue();
        if (SIDE_MODE_RANDOM == mode)
        {
            p.sideMode = TREE_SIDE_RANDOM;
        }
        else if (SIDE_MODE_SPIRAL == mode)
        {
            p.sideMode = TREE_SIDE_SPIRAL;
        }
        else if (SIDE_MODE_PLAY_PLANE == mode)
        {
            p.sideMode = TREE_SIDE_PLAY_PLANE;
        }
        else
        {
            p.sideMode = TREE_SIDE_ALTERNATE;
        }

        p.angleDegree = this->branchAngle->getReal();
        p.length = this->branchLength->getReal();
        p.lengthFalloff = this->lengthFalloff->getReal();
        p.droop = this->branchDroop->getReal();
        p.radiusFactor = this->branchRadiusFactor->getReal();
        p.levels = this->branchLevels->getInt();
        p.twigs = this->twigsPerBranch->getInt();
        p.tilingU = this->barkUVTiling->getVector2().x;
        p.tilingV = this->barkUVTiling->getVector2().y;
        p.radialSegments = this->radialSegments->getInt();
        p.detail = std::max(0.1f, this->detail->getReal());
        p.leafSize = this->leafSize->getReal();
        // No datablock, no leaves
        p.leafDensity = (true == this->leafDatablock->getString().empty()) ? 0.0f : this->leafDensity->getReal();
        p.leafStart = this->leafStart->getReal();
        // Rigid bark (no 'Swaying' Wind variant): the leaves must not leave their branches, so no branch sway at all
        p.branchSway = (true == hasSwayingDatablock(this->barkDatablock->getString())) ? this->branchSway->getReal() : 0.0f;
        p.rigidPlayPlane = true == this->walkableBranches->getBool() && TREE_SIDE_PLAY_PLANE == p.sideMode;
        p.playPlaneZOffset = this->playPlaneZOffset->getReal();

        const bool withWalkables = true == this->simulating && true == this->walkableBranches->getBool() && TREE_SIDE_PLAY_PLANE == p.sideMode;
        std::vector<WalkableBranchGeometry> walkableGeometries;

        generateTreeGeometry(p, this->branchMinThickness->getReal(), this->barkVertices, this->barkIndices, this->leafVertices, this->leafIndices, (true == withWalkables) ? &walkableGeometries : nullptr);

        this->barkTriangleCount = static_cast<unsigned int>(this->barkIndices.size() / 3);
        this->leafTriangleCount = static_cast<unsigned int>(this->leafIndices.size() / 3);

        this->walkableBranchList.clear();
        for (size_t i = 0; i < walkableGeometries.size(); ++i)
        {
            WalkableBranchGeometry& geometry = walkableGeometries[i];
            if (true == geometry.capsules.empty() || true == geometry.barkIndices.empty())
            {
                continue;
            }

            WalkableBranch branch;
            branch.pivot = geometry.pivot;
            branch.length = geometry.length;
            branch.barkVertices.swap(geometry.barkVertices);
            branch.barkIndices.swap(geometry.barkIndices);
            branch.leafVertices.swap(geometry.leafVertices);
            branch.leafIndices.swap(geometry.leafIndices);
            moveVerticesToPivot(branch.barkVertices, 14, branch.pivot);
            moveVerticesToPivot(branch.leafVertices, 14, branch.pivot);
            for (size_t c = 0; c < geometry.capsules.size(); ++c)
            {
                WalkableCapsule capsule;
                capsule.start = geometry.capsules[c].start - branch.pivot;
                capsule.end = geometry.capsules[c].end - branch.pivot;
                capsule.radiusStart = geometry.capsules[c].radiusStart;
                capsule.radiusEnd = geometry.capsules[c].radiusEnd;
                branch.capsules.push_back(capsule);
            }

            this->barkTriangleCount += static_cast<unsigned int>(branch.barkIndices.size() / 3);
            this->leafTriangleCount += static_cast<unsigned int>(branch.leafIndices.size() / 3);

            this->walkableBranchList.push_back(std::move(branch));
        }
    }

    void ProceduralTreeComponent::regenerate(void)
    {
        if (nullptr == this->gameObjectPtr)
        {
            return;
        }

        this->destroyTreeMesh();

        if (false == this->activated->getBool())
        {
            return;
        }

        this->buildGeometry();

        this->createTreeMesh();

        if (false == this->walkableBranchList.empty())
        {
            this->createWalkableBranches();
        }
    }

    void ProceduralTreeComponent::createTreeMesh(void)
    {
        if (true == this->barkIndices.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralTreeComponent] Nothing to build - the tree has no height");
            return;
        }

        const std::vector<float> vertices = this->barkVertices;
        const std::vector<Ogre::uint32> indices = this->barkIndices;
        const std::vector<float> leafVerts = this->leafVertices;
        const std::vector<Ogre::uint32> leafInds = this->leafIndices;

        GraphicsModule::RenderCommand renderCommand = [this, vertices, indices, leafVerts, leafInds]()
        {
            this->createTreeMeshInternal(vertices, indices);
            this->createLeafMeshInternal(leafVerts, leafInds);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralTreeComponent::createTreeMesh");

        this->barkVertices.clear();
        this->barkIndices.clear();
        this->leafVertices.clear();
        this->leafIndices.clear();
    }

    void ProceduralTreeComponent::createTreeMeshInternal(const std::vector<float>& vertices, const std::vector<Ogre::uint32>& indices)
    {
        Ogre::Root* root = Ogre::Root::getSingletonPtr();
        Ogre::RenderSystem* renderSystem = root->getRenderSystem();
        Ogre::VaoManager* vaoManager = renderSystem->getVaoManager();

        const Ogre::String meshName = this->gameObjectPtr->getName() + "_Tree_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());
        const Ogre::String groupName = Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME;

        {
            Ogre::MeshManager& meshMgr = Ogre::MeshManager::getSingleton();
            Ogre::MeshPtr existing = meshMgr.getByName(meshName, groupName);
            if (false == existing.isNull())
            {
                meshMgr.remove(existing->getHandle());
            }
        }

        const size_t floatsPerVertex = 14;
        const size_t numVerts = vertices.size() / floatsPerVertex;
        if (0 == numVerts || true == indices.empty())
        {
            return;
        }

        this->treeMesh = Ogre::MeshManager::getSingleton().createManual(meshName, groupName, &NOWA::gDummyMeshLoader);

        Ogre::VertexElement2Vec vertexElements;
        fillTreeVertexElements(vertexElements);

        Ogre::Vector3 minBounds(std::numeric_limits<float>::max());
        Ogre::Vector3 maxBounds(std::numeric_limits<float>::lowest());

        const size_t vertexDataSize = numVerts * floatsPerVertex * sizeof(float);
        float* vertexData = reinterpret_cast<float*>(OGRE_MALLOC_SIMD(vertexDataSize, Ogre::MEMCATEGORY_GEOMETRY));
        memcpy(vertexData, vertices.data(), vertexDataSize);

        for (size_t i = 0; i < numVerts; ++i)
        {
            const Ogre::Vector3 position(vertices[i * floatsPerVertex + 0], vertices[i * floatsPerVertex + 1], vertices[i * floatsPerVertex + 2]);
            minBounds.makeFloor(position);
            maxBounds.makeCeil(position);
        }
        // The branches sway with the wind
        minBounds -= treeSwayPad(this->branchSway->getReal());
        maxBounds += treeSwayPad(this->branchSway->getReal());

        Ogre::VertexBufferPacked* vertexBuffer = nullptr;
        try
        {
            vertexBuffer = vaoManager->createVertexBuffer(vertexElements, numVerts, Ogre::BT_IMMUTABLE, vertexData, true);
        }
        catch (Ogre::Exception& e)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralTreeComponent] Vertex buffer creation failed: " + e.getDescription());
            Ogre::MeshManager::getSingleton().remove(this->treeMesh->getHandle());
            this->treeMesh.reset();
            return;
        }

        const size_t indexDataSize = indices.size() * sizeof(Ogre::uint32);
        Ogre::uint32* indexData = reinterpret_cast<Ogre::uint32*>(OGRE_MALLOC_SIMD(indexDataSize, Ogre::MEMCATEGORY_GEOMETRY));
        memcpy(indexData, indices.data(), indexDataSize);

        Ogre::IndexBufferPacked* indexBuffer = vaoManager->createIndexBuffer(Ogre::IndexBufferPacked::IT_32BIT, indices.size(), Ogre::BT_IMMUTABLE, indexData, true);

        Ogre::VertexBufferPackedVec vertexBuffers;
        vertexBuffers.push_back(vertexBuffer);

        Ogre::VertexArrayObject* vao = vaoManager->createVertexArrayObject(vertexBuffers, indexBuffer, Ogre::OT_TRIANGLE_LIST);

        // Submesh 0: bark. Stage 2 adds the leaves as their own item, so their shadows can be switched alone.
        Ogre::SubMesh* subMesh = this->treeMesh->createSubMesh();
        subMesh->mVao[Ogre::VpNormal].push_back(vao);
        subMesh->mVao[Ogre::VpShadow].push_back(vao);

        Ogre::Aabb bounds;
        bounds.setExtents(minBounds, maxBounds);
        this->treeMesh->_setBounds(bounds, false);
        this->treeMesh->_setBoundingSphereRadius(bounds.getRadius());

        this->treeItem = this->gameObjectPtr->getSceneManager()->createItem(this->treeMesh, (true == this->gameObjectPtr->getSceneNode()->isStatic()) ? Ogre::SCENE_STATIC : Ogre::SCENE_DYNAMIC);
        markTreeSwaySubItems(this->treeItem);

        this->applyBarkDatablock();

        this->gameObjectPtr->getSceneNode()->attachObject(this->treeItem);
        this->gameObjectPtr->setDoNotDestroyMovableObject(true);
        this->gameObjectPtr->init(this->treeItem);
        // After init: init applies the GameObject's own cast shadows flag
        this->treeItem->setCastShadows(this->barkShadows->getBool());

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralTreeComponent] Tree built: " + Ogre::StringConverter::toString(this->barkTriangleCount) + " bark triangles");
    }

    void ProceduralTreeComponent::createLeafMeshInternal(const std::vector<float>& vertices, const std::vector<Ogre::uint32>& indices)
    {
        //  RUNS ON RENDER THREAD! After createTreeMeshInternal: the leaves copy render queue and flags from the bark item.
        const size_t floatsPerVertex = 14;
        const size_t numVerts = vertices.size() / floatsPerVertex;
        if (nullptr == this->treeItem || 0 == numVerts || true == indices.empty())
        {
            return;
        }

        Ogre::VaoManager* vaoManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getVaoManager();

        const Ogre::String meshName = this->gameObjectPtr->getName() + "_TreeLeaves_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());
        const Ogre::String groupName = Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME;

        {
            Ogre::MeshManager& meshMgr = Ogre::MeshManager::getSingleton();
            Ogre::MeshPtr existing = meshMgr.getByName(meshName, groupName);
            if (false == existing.isNull())
            {
                meshMgr.remove(existing->getHandle());
            }
        }

        this->leafMesh = Ogre::MeshManager::getSingleton().createManual(meshName, groupName, &NOWA::gDummyMeshLoader);

        Ogre::VertexElement2Vec vertexElements;
        fillTreeVertexElements(vertexElements);

        Ogre::Vector3 minBounds(std::numeric_limits<float>::max());
        Ogre::Vector3 maxBounds(std::numeric_limits<float>::lowest());
        for (size_t i = 0; i < numVerts; ++i)
        {
            const Ogre::Vector3 position(vertices[i * floatsPerVertex + 0], vertices[i * floatsPerVertex + 1], vertices[i * floatsPerVertex + 2]);
            minBounds.makeFloor(position);
            maxBounds.makeCeil(position);
        }
        // Room for the sway, so the leaves are not culled while they lean out of their resting box
        minBounds -= treeSwayPad(this->branchSway->getReal());
        maxBounds += treeSwayPad(this->branchSway->getReal());

        const size_t vertexDataSize = numVerts * floatsPerVertex * sizeof(float);
        float* vertexData = reinterpret_cast<float*>(OGRE_MALLOC_SIMD(vertexDataSize, Ogre::MEMCATEGORY_GEOMETRY));
        memcpy(vertexData, vertices.data(), vertexDataSize);

        Ogre::VertexBufferPacked* vertexBuffer = nullptr;
        try
        {
            vertexBuffer = vaoManager->createVertexBuffer(vertexElements, numVerts, Ogre::BT_IMMUTABLE, vertexData, true);
        }
        catch (Ogre::Exception& e)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ProceduralTreeComponent] Leaf vertex buffer creation failed: " + e.getDescription());
            Ogre::MeshManager::getSingleton().remove(this->leafMesh->getHandle());
            this->leafMesh.reset();
            return;
        }

        const size_t indexDataSize = indices.size() * sizeof(Ogre::uint32);
        Ogre::uint32* indexData = reinterpret_cast<Ogre::uint32*>(OGRE_MALLOC_SIMD(indexDataSize, Ogre::MEMCATEGORY_GEOMETRY));
        memcpy(indexData, indices.data(), indexDataSize);

        Ogre::IndexBufferPacked* indexBuffer = vaoManager->createIndexBuffer(Ogre::IndexBufferPacked::IT_32BIT, indices.size(), Ogre::BT_IMMUTABLE, indexData, true);

        Ogre::VertexBufferPackedVec vertexBuffers;
        vertexBuffers.push_back(vertexBuffer);

        Ogre::VertexArrayObject* vao = vaoManager->createVertexArrayObject(vertexBuffers, indexBuffer, Ogre::OT_TRIANGLE_LIST);

        Ogre::SubMesh* subMesh = this->leafMesh->createSubMesh();
        subMesh->mVao[Ogre::VpNormal].push_back(vao);
        subMesh->mVao[Ogre::VpShadow].push_back(vao);

        Ogre::Aabb bounds;
        bounds.setExtents(minBounds, maxBounds);
        this->leafMesh->_setBounds(bounds, false);
        this->leafMesh->_setBoundingSphereRadius(bounds.getRadius());

        const bool nodeIsStatic = this->gameObjectPtr->getSceneNode()->isStatic();
        this->leafItem = this->gameObjectPtr->getSceneManager()->createItem(this->leafMesh, (true == nodeIsStatic) ? Ogre::SCENE_STATIC : Ogre::SCENE_DYNAMIC);
        this->leafItem->setName(meshName);
        markTreeSwaySubItems(this->leafItem);

        this->applyLeafDatablock();

        // Same render queue, flags and GameObject binding as the bark: clicking the leaves selects the tree
        this->leafItem->setRenderQueueGroup(this->treeItem->getRenderQueueGroup());
        this->leafItem->setVisibilityFlags(this->treeItem->getVisibilityFlags());
        this->leafItem->setQueryFlags(this->treeItem->getQueryFlags());
        this->leafItem->getUserObjectBindings().setUserAny(Ogre::Any(this->gameObjectPtr.get()));
        this->leafItem->setCastShadows(this->leafShadows->getBool());

        this->gameObjectPtr->getSceneNode()->attachObject(this->leafItem);

        if (true == nodeIsStatic)
        {
            // notifyStaticDirty(Node*) alone does not refresh the Item's world AABB, see ProceduralBlockComponent grass
            this->gameObjectPtr->getSceneManager()->notifyStaticAabbDirty(this->leafItem);
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralTreeComponent] Leaves built: " + Ogre::StringConverter::toString(this->leafTriangleCount) + " leaf triangles");
    }

    void ProceduralTreeComponent::applyBarkDatablock(void)
    {
        if (nullptr == this->treeItem)
        {
            return;
        }

        const Ogre::String datablockName = this->barkDatablock->getString();
        if (true == datablockName.empty())
        {
            return;
        }

        // name + "Swaying" in the Wind HLMS first (the branches sway), then the plain datablock (rigid)
        Ogre::HlmsDatablock* datablock = findSwayingDatablock(datablockName);
        if (nullptr == datablock)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[ProceduralTreeComponent] Datablock '" + datablockName + "' not found - keeping the default material");
            return;
        }

        for (size_t i = 0; i < this->treeItem->getNumSubItems(); ++i)
        {
            this->treeItem->getSubItem(i)->setDatablock(datablock);
        }
    }

    void ProceduralTreeComponent::applyLeafDatablock(void)
    {
        if (nullptr == this->leafItem)
        {
            return;
        }

        const Ogre::String datablockName = this->leafDatablock->getString();
        if (true == datablockName.empty())
        {
            return;
        }

        // Same convention as ProceduralFoliageVolumeComponent and ProceduralBlockComponent: name + "Swaying" in the Wind HLMS.
        // Without a WindComponent the wind strength is 0, so the Swaying datablock simply stands still.
        Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingleton().getHlmsManager();
        Ogre::HlmsDatablock* datablock = nullptr;

        Ogre::Hlms* hlmsWind = hlmsManager->getHlms(Ogre::HLMS_USER0);
        if (nullptr != hlmsWind)
        {
            datablock = hlmsWind->getDatablock(datablockName + "Swaying");
        }

        if (nullptr == datablock)
        {
            datablock = hlmsManager->getDatablockNoDefault(datablockName);
            if (nullptr != datablock)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[ProceduralTreeComponent] No Wind datablock '" + datablockName + "Swaying' - leaves use '" + datablockName + "' and do not sway");
            }
        }

        if (nullptr == datablock)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[ProceduralTreeComponent] Leaf datablock '" + datablockName + "' not found - keeping the default material");
            return;
        }

        for (size_t i = 0; i < this->leafItem->getNumSubItems(); ++i)
        {
            this->leafItem->getSubItem(i)->setDatablock(datablock);
        }
    }

    void ProceduralTreeComponent::createWalkableBranches(void)
    {
        OgreNewt::World* ogreNewt = AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt();
        if (nullptr == ogreNewt || nullptr == this->treeItem)
        {
            this->walkableBranchList.clear();
            return;
        }

        // The branch bodies live in world space; the tree node does not move while the simulation runs
        const Ogre::Vector3 treePosition = this->gameObjectPtr->getPosition();
        const Ogre::Quaternion treeOrientation = this->gameObjectPtr->getOrientation();
        const Ogre::Vector3 treeScale = this->gameObjectPtr->getScale();

        // Nodes and Items on the render thread. The nodes are dynamic children of the root: the bodies drive them with
        // world transforms, and the tree's own node may be static.
        GraphicsModule::RenderCommand renderCommand = [this, treePosition, treeOrientation, treeScale]()
        {
            Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
            Ogre::HlmsDatablock* barkDatablock = findSwayingDatablock(this->barkDatablock->getString());
            Ogre::HlmsDatablock* leafDatablock = findSwayingDatablock(this->leafDatablock->getString());
            const Ogre::String baseName = this->gameObjectPtr->getName() + "_TreeBranch_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_";
            const Ogre::Vector3 swayPad = treeSwayPad(this->branchSway->getReal());

            for (size_t i = 0; i < this->walkableBranchList.size(); ++i)
            {
                WalkableBranch& branch = this->walkableBranchList[i];

                branch.node = sceneManager->getRootSceneNode()->createChildSceneNode(Ogre::SCENE_DYNAMIC);
                // The game object at the node: the ground rays of the player (PhysicsActiveComponent::getContactBelow) take the hit game object from
                // the user any of the body's node. Without it a branch was hit, but with no game object: the player stood on it "in the air" (the jump
                // animation kept playing) and the walking state never treated it as ground.
                branch.node->getUserObjectBindings().setUserAny(Ogre::Any(this->gameObjectPtr.get()));
                branch.node->setPosition(treePosition + treeOrientation * (treeScale * branch.pivot));
                branch.node->setOrientation(treeOrientation);
                branch.node->setScale(treeScale);

                const Ogre::String index = Ogre::StringConverter::toString(static_cast<unsigned int>(i));

                Ogre::Item* items[2] = {nullptr, nullptr};

                branch.barkMesh = createPackedTreeMesh(baseName + index, branch.barkVertices, branch.barkIndices, swayPad);
                if (false == branch.barkMesh.isNull())
                {
                    branch.barkItem = sceneManager->createItem(branch.barkMesh, Ogre::SCENE_DYNAMIC);
                    markTreeSwaySubItems(branch.barkItem);
                    if (nullptr != barkDatablock)
                    {
                        branch.barkItem->getSubItem(0)->setDatablock(barkDatablock);
                    }
                    branch.barkItem->setCastShadows(this->barkShadows->getBool());
                    items[0] = branch.barkItem;
                }

                branch.leafMesh = createPackedTreeMesh(baseName + index + "_Leaves", branch.leafVertices, branch.leafIndices, swayPad);
                if (false == branch.leafMesh.isNull())
                {
                    branch.leafItem = sceneManager->createItem(branch.leafMesh, Ogre::SCENE_DYNAMIC);
                    markTreeSwaySubItems(branch.leafItem);
                    if (nullptr != leafDatablock)
                    {
                        branch.leafItem->getSubItem(0)->setDatablock(leafDatablock);
                    }
                    branch.leafItem->setCastShadows(this->leafShadows->getBool());
                    items[1] = branch.leafItem;
                }

                // Same render queue, flags and GameObject binding as the tree: clicking a branch selects the tree
                for (int k = 0; k < 2; ++k)
                {
                    if (nullptr == items[k])
                    {
                        continue;
                    }
                    items[k]->setRenderQueueGroup(this->treeItem->getRenderQueueGroup());
                    items[k]->setVisibilityFlags(this->treeItem->getVisibilityFlags());
                    items[k]->setQueryFlags(this->treeItem->getQueryFlags());
                    items[k]->getUserObjectBindings().setUserAny(Ogre::Any(this->gameObjectPtr.get()));
                    branch.node->attachObject(items[k]);
                }

                // The CPU copies are not needed any more
                branch.barkVertices.clear();
                branch.barkIndices.clear();
                branch.leafVertices.clear();
                branch.leafIndices.clear();
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralTreeComponent::createWalkableBranches");

        // Bodies and hinges on the logic thread, like PhysicsActiveComponent
        const unsigned int categoryId = this->gameObjectPtr->getCategoryId();
        const OgreNewt::MaterialID* materialId = AppStateManager::getSingletonPtr()->getGameObjectController()->getMaterialID(this->gameObjectPtr.get(), ogreNewt);
        const Ogre::Vector3 pin = treeOrientation * Ogre::Vector3::UNIT_Z;
        const Ogre::Real radiusScale = std::max(treeScale.x, treeScale.y);
        const Ogre::Real mass = this->branchMass->getReal();
        const Ogre::Real maxBend = this->branchMaxBend->getReal();

        for (size_t i = 0; i < this->walkableBranchList.size(); ++i)
        {
            WalkableBranch& branch = this->walkableBranchList[i];
            if (nullptr == branch.node)
            {
                continue;
            }

            // One tapered capsule per segment, in body space (origin = pivot). A Newton capsule lies along its local x axis.
            std::vector<OgreNewt::CollisionPtr> collisions;
            Ogre::Vector3 massCentre = Ogre::Vector3::ZERO;
            Ogre::Real totalLength = 0.0f;
            for (size_t c = 0; c < branch.capsules.size(); ++c)
            {
                const Ogre::Vector3 a = treeScale * branch.capsules[c].start;
                const Ogre::Vector3 b = treeScale * branch.capsules[c].end;
                Ogre::Vector3 direction = b - a;
                const Ogre::Real length = direction.normalise();
                if (length < 0.001f)
                {
                    continue;
                }

                const Ogre::Vector3 size(branch.capsules[c].radiusStart * radiusScale, length, branch.capsules[c].radiusEnd * radiusScale);
                OgreNewt::CollisionPrimitives::Capsule* capsule = new OgreNewt::CollisionPrimitives::Capsule(ogreNewt, size, categoryId, Ogre::Vector3::UNIT_X.getRotationTo(direction), (a + b) * 0.5f);
                collisions.push_back(OgreNewt::CollisionPtr(capsule));

                massCentre += (a + b) * 0.5f * length;
                totalLength += length;
            }

            if (true == collisions.empty())
            {
                continue;
            }
            massCentre = massCentre * (1.0f / std::max(0.001f, totalLength));

            OgreNewt::CollisionPtr compound(new OgreNewt::CollisionPrimitives::CompoundCollision(ogreNewt, collisions, categoryId));

            branch.body = new OgreNewt::Body(ogreNewt, this->gameObjectPtr->getSceneManager(), compound);
            NOWA::AppStateManager::getSingletonPtr()->getOgreNewtModule()->registerRenderCallbackForBody(branch.body);

            // A rod around its centre: m * L^2 / 12 across, a little along
            const Ogre::Real across = mass * totalLength * totalLength / 12.0f;
            branch.body->setMassMatrix(mass, Ogre::Vector3(across, across, across));
            branch.body->setCenterOfMass(massCentre);
            // No force callback: no gravity. The riders press the branch down, the hinge spring lifts it back.
            branch.body->setGravity(Ogre::Vector3::ZERO);
            branch.body->setLinearDamping(0.1f);
            branch.body->setAngularDamping(Ogre::Vector3(0.1f, 0.1f, 0.1f));
            branch.body->setAutoSleep(0);
            branch.body->setType(categoryId);
            branch.body->setMaterialGroupID(materialId);

            const Ogre::Vector3 pivotWorld = treePosition + treeOrientation * (treeScale * branch.pivot);
            branch.body->attachNode(branch.node);
            branch.body->setPositionOrientation(pivotWorld, treeOrientation);

            branch.joint = new OgreNewt::Hinge(branch.body, nullptr, pivotWorld, pin);
            branch.joint->SetSpringAndDamping(true, false, 0.1f, this->branchSpring->getReal(), this->branchDamper->getReal());
            branch.joint->EnableLimits(maxBend > 0.0f);
            if (maxBend > 0.0f)
            {
                branch.joint->SetLimits(Ogre::Degree(-maxBend), Ogre::Degree(maxBend));
            }
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ProceduralTreeComponent] Walkable branches: " + Ogre::StringConverter::toString(static_cast<unsigned int>(this->walkableBranchList.size())));
    }

    void ProceduralTreeComponent::destroyWalkableBranches(void)
    {
        if (true == this->walkableBranchList.empty())
        {
            return;
        }

        OgreNewt::World* ogreNewt = AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt();

        // Wait for the running physics update, see PhysicsComponent::destroyBody
        if (nullptr != ogreNewt && false == ogreNewt->isShuttingDown())
        {
            ogreNewt->Sync();
        }

        for (size_t i = 0; i < this->walkableBranchList.size(); ++i)
        {
            WalkableBranch& branch = this->walkableBranchList[i];

            if (nullptr != branch.joint)
            {
                if (nullptr != ogreNewt)
                {
                    branch.joint->destroyJoint(ogreNewt);
                }
                delete branch.joint;
                branch.joint = nullptr;
            }

            if (nullptr != branch.body)
            {
                boost::shared_ptr<EventDataDeleteBody> deleteBodyEvent(boost::make_shared<EventDataDeleteBody>(branch.body));
                AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(deleteBodyEvent);

                branch.body->setRenderUpdateCallback(nullptr);
                branch.body->removeForceAndTorqueCallback();
                branch.body->removeNodeUpdateNotify();
                branch.body->detachNode();
                branch.body->removeDestructorCallback();
                delete branch.body;
                branch.body = nullptr;
            }
        }

        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
            for (size_t i = 0; i < this->walkableBranchList.size(); ++i)
            {
                WalkableBranch& branch = this->walkableBranchList[i];

                if (nullptr != branch.node)
                {
                    branch.node->detachAllObjects();
                    NOWA::GraphicsModule::getInstance()->removeTrackedNode(branch.node);
                    sceneManager->destroySceneNode(branch.node);
                    branch.node = nullptr;
                }
                if (nullptr != branch.barkItem)
                {
                    sceneManager->destroyItem(branch.barkItem);
                    branch.barkItem = nullptr;
                }
                if (nullptr != branch.leafItem)
                {
                    sceneManager->destroyItem(branch.leafItem);
                    branch.leafItem = nullptr;
                }
                if (false == branch.barkMesh.isNull())
                {
                    Ogre::MeshManager::getSingleton().remove(branch.barkMesh->getHandle());
                    branch.barkMesh.reset();
                }
                if (false == branch.leafMesh.isNull())
                {
                    Ogre::MeshManager::getSingleton().remove(branch.leafMesh->getHandle());
                    branch.leafMesh.reset();
                }
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralTreeComponent::destroyWalkableBranches");

        this->walkableBranchList.clear();
    }

    void ProceduralTreeComponent::destroyTreeMesh(void)
    {
        this->destroyWalkableBranches();

        if (nullptr == this->treeItem && nullptr == this->treeMesh && nullptr == this->leafItem && nullptr == this->leafMesh)
        {
            return;
        }

        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            if (nullptr != this->leafItem)
            {
                if (this->leafItem->getParentSceneNode())
                {
                    this->leafItem->getParentSceneNode()->detachObject(this->leafItem);
                }
                this->gameObjectPtr->getSceneManager()->destroyItem(this->leafItem);
                this->leafItem = nullptr;
            }

            if (this->leafMesh)
            {
                Ogre::MeshManager::getSingleton().remove(this->leafMesh->getHandle());
                this->leafMesh.reset();
            }

            if (nullptr != this->treeItem)
            {
                if (this->treeItem->getParentSceneNode())
                {
                    this->treeItem->getParentSceneNode()->detachObject(this->treeItem);
                }
                this->gameObjectPtr->getSceneManager()->destroyItem(this->treeItem);
                this->treeItem = nullptr;
                this->gameObjectPtr->nullMovableObject();
            }

            if (this->treeMesh)
            {
                Ogre::MeshManager::getSingleton().remove(this->treeMesh->getHandle());
                this->treeMesh.reset();
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralTreeComponent::destroyTreeMesh");
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    // Attribute access
    ///////////////////////////////////////////////////////////////////////////////////////////////

    void ProceduralTreeComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);
        this->regenerate();
    }

    bool ProceduralTreeComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void ProceduralTreeComponent::setSeed(int seed)
    {
        this->seed->setValue(seed);
        this->regenerate();
    }

    int ProceduralTreeComponent::getSeed(void) const
    {
        return this->seed->getInt();
    }

    void ProceduralTreeComponent::setTrunkHeight(Ogre::Real trunkHeight)
    {
        this->trunkHeight->setValue(std::max(0.5f, trunkHeight));
        this->regenerate();
    }

    Ogre::Real ProceduralTreeComponent::getTrunkHeight(void) const
    {
        return this->trunkHeight->getReal();
    }

    void ProceduralTreeComponent::setBranchCount(int branchCount)
    {
        this->branchCount->setValue(std::max(0, branchCount));
        this->regenerate();
    }

    int ProceduralTreeComponent::getBranchCount(void) const
    {
        return this->branchCount->getInt();
    }

    void ProceduralTreeComponent::setSideMode(const Ogre::String& sideMode)
    {
        this->sideMode->setListSelectedValue(sideMode);
        this->regenerate();
    }

    Ogre::String ProceduralTreeComponent::getSideMode(void) const
    {
        return this->sideMode->getListSelectedValue();
    }

    void ProceduralTreeComponent::setBarkDatablock(const Ogre::String& datablockName)
    {
        this->barkDatablock->setValue(datablockName);

        // With or without a 'Swaying' variant the sway weights change (leaves on rigid bark do not move with their branch)
        if (this->branchSway->getReal() > 0.0f)
        {
            this->regenerate();
            return;
        }

        // Material only, the geometry does not change
        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->applyBarkDatablock();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralTreeComponent::setBarkDatablock");
    }

    Ogre::String ProceduralTreeComponent::getBarkDatablock(void) const
    {
        return this->barkDatablock->getString();
    }

    void ProceduralTreeComponent::setBarkShadows(bool barkShadows)
    {
        this->barkShadows->setValue(barkShadows);

        GraphicsModule::RenderCommand renderCommand = [this, barkShadows]()
        {
            if (nullptr != this->treeItem)
            {
                this->treeItem->setCastShadows(barkShadows);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralTreeComponent::setBarkShadows");
    }

    bool ProceduralTreeComponent::getBarkShadows(void) const
    {
        return this->barkShadows->getBool();
    }

    unsigned int ProceduralTreeComponent::getBarkTriangleCount(void) const
    {
        return this->barkTriangleCount;
    }

    void ProceduralTreeComponent::setLeafDatablock(const Ogre::String& datablockName)
    {
        this->leafDatablock->setValue(datablockName);
        this->regenerate();
    }

    Ogre::String ProceduralTreeComponent::getLeafDatablock(void) const
    {
        return this->leafDatablock->getString();
    }

    void ProceduralTreeComponent::setLeafShadows(bool leafShadows)
    {
        this->leafShadows->setValue(leafShadows);

        GraphicsModule::RenderCommand renderCommand = [this, leafShadows]()
        {
            if (nullptr != this->leafItem)
            {
                this->leafItem->setCastShadows(leafShadows);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ProceduralTreeComponent::setLeafShadows");
    }

    bool ProceduralTreeComponent::getLeafShadows(void) const
    {
        return this->leafShadows->getBool();
    }

    unsigned int ProceduralTreeComponent::getLeafTriangleCount(void) const
    {
        return this->leafTriangleCount;
    }

    void ProceduralTreeComponent::setWalkableBranches(bool walkableBranches)
    {
        this->walkableBranches->setValue(walkableBranches);
        if (true == this->simulating)
        {
            this->regenerate();
        }
    }

    bool ProceduralTreeComponent::getWalkableBranches(void) const
    {
        return this->walkableBranches->getBool();
    }

    unsigned int ProceduralTreeComponent::getWalkableBranchCount(void) const
    {
        return static_cast<unsigned int>(this->walkableBranchList.size());
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////
    //  Lua API
    ///////////////////////////////////////////////////////////////////////////////////////////////

    ProceduralTreeComponent* getProceduralTreeComponent(GameObject* go)
    {
        return NOWA::makeStrongPtr(go->getComponent<ProceduralTreeComponent>()).get();
    }

    ProceduralTreeComponent* getProceduralTreeComponentFromName(GameObject* go, const Ogre::String& name)
    {
        return NOWA::makeStrongPtr(go->getComponentFromName<ProceduralTreeComponent>(name)).get();
    }

    void ProceduralTreeComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        luabind::module(lua)[luabind::class_<ProceduralTreeComponent, GameObjectComponent>("ProceduralTreeComponent")
                .def("setActivated", &ProceduralTreeComponent::setActivated)
                .def("isActivated", &ProceduralTreeComponent::isActivated)
                .def("setSeed", &ProceduralTreeComponent::setSeed)
                .def("getSeed", &ProceduralTreeComponent::getSeed)
                .def("setTrunkHeight", &ProceduralTreeComponent::setTrunkHeight)
                .def("getTrunkHeight", &ProceduralTreeComponent::getTrunkHeight)
                .def("setBranchCount", &ProceduralTreeComponent::setBranchCount)
                .def("getBranchCount", &ProceduralTreeComponent::getBranchCount)
                .def("setSideMode", &ProceduralTreeComponent::setSideMode)
                .def("getSideMode", &ProceduralTreeComponent::getSideMode)
                .def("setBarkDatablock", &ProceduralTreeComponent::setBarkDatablock)
                .def("getBarkDatablock", &ProceduralTreeComponent::getBarkDatablock)
                .def("setBarkShadows", &ProceduralTreeComponent::setBarkShadows)
                .def("getBarkShadows", &ProceduralTreeComponent::getBarkShadows)
                .def("getBarkTriangleCount", &ProceduralTreeComponent::getBarkTriangleCount)
                .def("setLeafDatablock", &ProceduralTreeComponent::setLeafDatablock)
                .def("getLeafDatablock", &ProceduralTreeComponent::getLeafDatablock)
                .def("setLeafShadows", &ProceduralTreeComponent::setLeafShadows)
                .def("getLeafShadows", &ProceduralTreeComponent::getLeafShadows)
                .def("getLeafTriangleCount", &ProceduralTreeComponent::getLeafTriangleCount)
                .def("setWalkableBranches", &ProceduralTreeComponent::setWalkableBranches)
                .def("getWalkableBranches", &ProceduralTreeComponent::getWalkableBranches)
                .def("getWalkableBranchCount", &ProceduralTreeComponent::getWalkableBranchCount)
                .def("regenerate", &ProceduralTreeComponent::regenerate)];

        LuaScriptApi::getInstance()->addClassToCollection("ProceduralTreeComponent", "class inherits GameObjectComponent", ProceduralTreeComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralTreeComponent", "void setActivated(bool activated)", "Activates or deactivates the tree. Deactivating destroys its geometry.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralTreeComponent", "void setSeed(int seed)", "Sets the layout seed and rebuilds. The same seed always gives the same tree.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralTreeComponent", "int getSeed()", "Gets the layout seed.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralTreeComponent", "void setTrunkHeight(float height)", "Sets the trunk height in meters and rebuilds.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralTreeComponent", "float getTrunkHeight()", "Gets the trunk height in meters.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralTreeComponent", "void setBranchCount(int count)", "Exactly this many branches, 0 = one every 'Branch Spacing' meters by chance. Rebuilds.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralTreeComponent", "int getBranchCount()", "Gets the branch count attribute (0 = random).");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralTreeComponent", "void setSideMode(string mode)", "'Random', 'Alternate', 'Spiral' or 'Play Plane'. Rebuilds.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralTreeComponent", "string getSideMode()", "Gets the side mode.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralTreeComponent", "void setBarkDatablock(string name)", "Sets the bark datablock. Material only, no rebuild.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralTreeComponent", "string getBarkDatablock()", "Gets the bark datablock name.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralTreeComponent", "void setBarkShadows(bool shadows)", "Whether trunk and branches cast shadows. No rebuild.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralTreeComponent", "bool getBarkShadows()", "Gets whether trunk and branches cast shadows.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralTreeComponent", "int getBarkTriangleCount()", "Number of bark triangles after the last build.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralTreeComponent", "void setLeafDatablock(string name)", "Sets the leaf datablock (its 'Swaying' Wind variant is used when it exists) and rebuilds. Empty = no leaves.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralTreeComponent", "string getLeafDatablock()", "Gets the leaf datablock name.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralTreeComponent", "void setLeafShadows(bool shadows)", "Whether the leaves cast shadows. No rebuild.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralTreeComponent", "bool getLeafShadows()", "Gets whether the leaves cast shadows.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralTreeComponent", "int getLeafTriangleCount()", "Number of leaf triangles after the last build.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralTreeComponent", "void setWalkableBranches(bool walkable)", "Play Plane only: main branches become springy physics bodies while the simulation runs.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralTreeComponent", "bool getWalkableBranches()", "Gets whether the main branches are walkable bodies.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralTreeComponent", "int getWalkableBranchCount()", "Number of walkable branch bodies while the simulation runs, else 0.");
        LuaScriptApi::getInstance()->addClassToCollection("ProceduralTreeComponent", "void regenerate()", "Rebuilds the tree. Only needed to collapse several changes into one rebuild.");

        gameObjectClass.def("getProceduralTreeComponent", (ProceduralTreeComponent * (*)(GameObject*)) & getProceduralTreeComponent);
        gameObjectClass.def("getProceduralTreeComponentFromName", &getProceduralTreeComponentFromName);
        gameObjectControllerClass.def("castProceduralTreeComponent", &GameObjectController::cast<ProceduralTreeComponent>);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "ProceduralTreeComponent getProceduralTreeComponent()", "Gets the ProceduralTreeComponent from this GameObject.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "ProceduralTreeComponent getProceduralTreeComponentFromName(string name)", "Gets a named ProceduralTreeComponent from this GameObject.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "ProceduralTreeComponent castProceduralTreeComponent(ProceduralTreeComponent other)", "Casts for Lua auto-completion support.");
    }

} // namespace NOWA
