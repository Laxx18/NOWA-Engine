#include "OgreNewt_Stdafx.h"
#include "OgreNewt_BuoyancyBody.h"
#include "OgreNewt_BodyNotify.h"
#include "OgreNewt_World.h"

#include "ndBodyDynamic.h"
#include "ndBodyKinematic.h"
#include "ndBodyTriggerVolume.h"
#include "ndContact.h"
#include "ndShapeInstance.h"
#include "ndSharedPtr.h"
#include "ndWorld.h"

#include <cmath>

namespace OgreNewt
{
    // ============================================================
    // Internal ND4 trigger implementing Archimedes buoyancy
    // ============================================================
    class OgreNewtBuoyancyTriggerVolume : public ndBodyTriggerVolume
    {
    public:
        explicit OgreNewtBuoyancyTriggerVolume(BuoyancyForceTriggerCallback* cb) :
            ndBodyTriggerVolume(),
            m_cb(cb),
            m_gravity(0.0f, -9.81f, 0.0f, 0.0f),
            m_viscosity(0.99f),
            // FIX: density now lives directly on the trigger (like gravity/viscosity/waves
            // below) instead of being smuggled through the visiting body's collision shape
            // material - see SetDensity() and applyBuoyancy() for the full rationale.
            m_density(0.9f),
            m_plane(ndVector::m_zero),
            m_hasPlane(false),
            m_time(0.0f),
            m_waveAmplitude(0.0f),
            m_waveFrequency(0.0f),
            m_submerged(false)
        {
            // Make sure this kinematic body has a non-zero mass matrix to keep ND happy.
            SetMassMatrix(1.0f, 1.0f, 1.0f, 1.0f);
        }

        void SetGravity(const ndVector& g)
        {
            m_gravity = g;
        }

        void SetViscosity(ndFloat32 v)
        {
            m_viscosity = v;
        }

        void SetDensity(ndFloat32 density)
        {
            m_density = density;
        }

        void SetPlane(const ndPlane& plane)
        {
            m_plane = plane;
            m_hasPlane = true;
        }

        void ClearPlane()
        {
            m_hasPlane = false;
            m_plane = ndVector::m_zero;
        }

        void SetWaveAmplitude(ndFloat32 amplitude)
        {
            m_waveAmplitude = amplitude;
        }

        void SetWaveFrequency(ndFloat32 frequency)
        {
            m_waveFrequency = frequency;
        }

        void SetSubmerged(bool submerged)
        {
            m_submerged = submerged;
        }

        void SpecialUpdate(ndFloat32 timestep) override
        {
            // FIX: The wave time used to be advanced inside applyBuoyancy(), which runs once PER BODY inside the volume and per sub step.
            // With e.g. 100 bodies inside, the time ran 100 times too fast, so a 0.5 Hz wave became a ~50 Hz jitter, which averaged out to nothing.
            // Advanced exactly once per physics step here, before the base class calls OnTrigger() for every contact.
            m_time += timestep;
            ndBodyTriggerVolume::SpecialUpdate(timestep);
        }

        void OnTriggerEnter(ndBodyKinematic* const body, ndFloat32 timestep) override
        {
            if (!m_hasPlane && !m_submerged)
            {
                calculatePlane(body);
            }

            if (m_cb)
            {
                if (Body* visitor = bodyToOgre(body))
                {
                    m_cb->OnEnter(visitor);
                }
            }
        }

        void OnTrigger(const ndContact* const contact, ndFloat32 timestep) override
        {
            // 1) Apply Archimedes buoyancy (pure ND4 style + optional waves)
            applyBuoyancy(contact, timestep);

            // 2) Forward "inside" event to OgreNewt callback (Lua etc.)
            if (!m_cb || !contact)
            {
                return;
            }

            ndBodyKinematic* const self = static_cast<ndBodyKinematic*>(this);
            ndBodyKinematic* const otherKinematic = (contact->GetBody0() != self) ? contact->GetBody0()->GetAsBodyKinematic() : contact->GetBody1()->GetAsBodyKinematic();

            if (!otherKinematic)
            {
                return;
            }

            if (Body* visitor = bodyToOgre(otherKinematic))
            {
                m_cb->OnInside(visitor);
            }
        }

        void OnTriggerExit(ndBodyKinematic* const body, ndFloat32 timestep) override
        {
            if (m_cb)
            {
                if (Body* visitor = bodyToOgre(body))
                {
                    m_cb->OnExit(visitor);
                }
            }
        }

    private:
        static Body* bodyToOgre(ndBodyKinematic* const body)
        {
            if (!body)
            {
                return nullptr;
            }

            ndSharedPtr<ndBodyNotify>& notifyPtr = body->GetNotifyCallback();
            if (notifyPtr)
            {
                if (auto* ogreNotify = dynamic_cast<BodyNotify*>(*notifyPtr))
                {
                    return ogreNotify->GetOgreNewtBody();
                }
            }
            return nullptr;
        }

        /// Optional: if no plane explicitly set, compute a plane by raycasting.
        void calculatePlane(ndBodyKinematic* const body)
        {
            class ndCastTriggerPlane : public ndRayCastClosestHitCallback
            {
            public:
                ndUnsigned32 OnRayPrecastAction(const ndBody* const body, const ndShapeInstance*) override
                {
                    // Ignore other trigger volumes
                    return ((ndBody*)body)->GetAsBodyTriggerVolume() ? 1u : 0u;
                }
            };

            ndMatrix matrix(body->GetMatrix());
            ndVector p0(matrix.m_posit);
            ndVector p1(matrix.m_posit);

            // TODO: Make configureable?
            p0.m_y += 30.0f;
            p1.m_y -= 30.0f;

            ndCastTriggerPlane rayCaster;
            m_hasPlane = body->GetScene()->RayCast(rayCaster, p0, p1);
            if (m_hasPlane)
            {
                ndFloat32 dist = -rayCaster.m_contact.m_normal.DotProduct(rayCaster.m_contact.m_point).GetScalar();
                m_plane = ndPlane(rayCaster.m_contact.m_normal, dist);
            }
        }

        void applyBuoyancy(const ndContact* const contact, ndFloat32 timestep)
        {
            if (!contact)
            {
                return;
            }

            ndBodyKinematic* const self = static_cast<ndBodyKinematic*>(this);
            ndBodyKinematic* const kinBody = (contact->GetBody0() != self) ? contact->GetBody0()->GetAsBodyKinematic() : contact->GetBody1()->GetAsBodyKinematic();

            if (!kinBody)
            {
                return;
            }

            ndBodyDynamic* const body = kinBody->GetAsBodyDynamic();
            if (!body)
            {
                return;
            }

            if (!m_submerged && !m_hasPlane)
            {
                calculatePlane(kinBody);
            }

            if ((!m_submerged && !m_hasPlane) || body->GetInvMass() == 0.0f)
            {
                return;
            }

            ndVector mass(body->GetMassMatrix());
            const ndFloat32 bodyMass = mass.m_w;
            if (bodyMass <= 0.0f)
            {
                return;
            }

            ndMatrix matrix(body->GetMatrix());
            ndShapeInstance& collision = body->GetCollisionShape();

            const ndFloat32 shapeVolume = collision.GetVolume();
            if (shapeVolume <= 0.0f)
            {
                return;
            }

            ndVector centerOfPressure(ndVector::m_zero);
            ndFloat32 volume = 0.0f;

            // Share of the body inside THIS volume (1 = completely), see below. Scales the lift and the drag.
            ndFloat32 share = 1.0f;

            if (m_submerged)
            {
                // The whole trigger volume is water: the force acts at the center of mass (no torque).
                // Attention: formerly always the full body volume. A body at the border of two touching water volumes (e.g. Level31: Pool_Entry
                // below Pool_Maze) is inside both triggers and got the full lift TWICE: twice the buoyancy against its gravity pushed it back up,
                // the border acted like a floor and the player could not dive down into the lower volume. Now each volume lifts only the share
                // of the body that is inside it (overlap of the two bounding boxes), so two touching volumes add up to one.
                ndVector triggerMin;
                ndVector triggerMax;
                self->GetCollisionShape().CalculateAabb(self->GetMatrix(), triggerMin, triggerMax);
                ndVector bodyMin;
                ndVector bodyMax;
                collision.CalculateAabb(matrix, bodyMin, bodyMax);

                ndFloat32 bodyBoxVolume = 1.0f;
                ndFloat32 insideBoxVolume = 1.0f;
                for (ndInt32 axis = 0; axis < 3; ++axis)
                {
                    const ndFloat32 bodyExtent = bodyMax[axis] - bodyMin[axis];
                    const ndFloat32 insideExtent = ndMin(bodyMax[axis], triggerMax[axis]) - ndMax(bodyMin[axis], triggerMin[axis]);
                    if (bodyExtent > ndFloat32(1.0e-4f))
                    {
                        bodyBoxVolume *= bodyExtent;
                        insideBoxVolume *= ndMax(insideExtent, ndFloat32(0.0f));
                    }
                }
                share = ndClamp(insideBoxVolume / bodyBoxVolume, ndFloat32(0.0f), ndFloat32(1.0f));
                if (share <= ndFloat32(0.0f))
                {
                    return;
                }
                volume = shapeVolume * share;
            }
            else
            {
                // Only the part below the fluid plane (negative side of the plane) is submerged
                volume = collision.CalculateBuoyancyCenterOfPresure(centerOfPressure, matrix, m_plane);

                if (volume <= 0.0f)
                {
                    return;
                }

                ndVector cog(body->GetCentreOfMass());
                centerOfPressure -= matrix.TransformVector(cog);
            }

            // Density resolution order:
            // 1) per-body override, if the callback layer supplies one (e.g. NOWA's
            //    PhysicsBuoyancyTriggerCallback reads it off the visiting GameObject's own
            //    PhysicsActiveComponent, if it has one) - lets a wooden crate float and a
            //    metal crate sink in the very same water volume.
            // 2) this trigger's own m_density (set via
            //    BuoyancyBody::setWaterToSolidVolumeRatio(), pushed to the trigger exactly
            //    like gravity/viscosity/wave params already were) - used for any body with
            //    no per-body override.
            // Neither path reads from the visitor's own (commonly shared/cached) collision
            // shape material anymore - see BuoyancyForceTriggerCallback::OnEnter() /
            // getDensityOverride() for why that used to be fragile.
            ndFloat32 density = m_density;

            if (m_cb)
            {
                if (Body* visitorOgre = bodyToOgre(kinBody))
                {
                    Ogre::Real overrideDensity = 0.0f;
                    if (true == m_cb->getDensityOverride(visitorOgre, overrideDensity))
                    {
                        // Negative = the callback layer excludes this body (NOWA: category not in the water's Categories).
                        // No buoyancy, no drag, no waves: return before anything touches the body.
                        if (overrideDensity < 0.0f)
                        {
                            return;
                        }
                        density = static_cast<ndFloat32>(overrideDensity);
                    }
                }
            }

            if (density <= 0.0f)
            {
                density = 0.7f; // "light-ish" default
            }

            const ndFloat32 displacedVolume = density * shapeVolume;

            const ndFloat32 displacedMass = bodyMass * volume / displacedVolume;

            // Buoyant force is opposite to gravity.
            ndVector gravity = m_gravity;
            if (gravity.DotProduct(gravity).GetScalar() == 0.0f)
            {
                return;
            }

            ndVector force = gravity.Scale(-displacedMass);
            ndVector torque = centerOfPressure.CrossProduct(force);

            body->SetForce(body->GetForce() + force);
            body->SetTorque(body->GetTorque() + torque);

            const ndFloat32 drag = m_viscosity; // 0..1

            ndVector vel = body->GetVelocity();
            ndVector omega = body->GetOmega();

            if (m_submerged)
            {
                // Completely under water: damping on all axes, so that bodies do not drift away endlessly. Only by the share inside this
                // volume, so the border of two touching volumes does not damp twice.
                vel = vel.Scale(ndFloat32(1.0f) - (ndFloat32(1.0f) - drag) * share);
            }
            else
            {
                // Damping: only vertical velocity
                vel.m_y *= drag;
            }
            omega = omega.Scale(drag);

            body->SetVelocity(vel);
            body->SetOmega(omega);

            // Optional gentle wave force
            if (m_waveAmplitude > ndFloat32(0.0f) && m_waveFrequency > ndFloat32(0.0f))
            {
                const ndFloat32 twoPi = ndFloat32(6.28318530717958647692f);
                const ndFloat32 omegaWave = twoPi * m_waveFrequency;

                // Own phase per body (derived from its id), so that not all bodies move in sync
                const ndUnsigned32 hash = body->GetId() * 2654435761u;
                const ndFloat32 phase = ndFloat32(hash % 6283u) * ndFloat32(0.001f);

                if (m_submerged)
                {
                    // Hovering: Smooth 3D drift. Slightly different frequencies per axis, so that the movement does not look like a straight line
                    ndVector drift(ndFloat32(std::sin(omegaWave * m_time + phase)), ndFloat32(std::sin(omegaWave * ndFloat32(0.8f) * m_time + phase * ndFloat32(1.7f))),
                        ndFloat32(std::sin(omegaWave * ndFloat32(1.3f) * m_time + phase * ndFloat32(2.3f))), ndFloat32(0.0f));

                    ndVector waveForce = drift.Scale(m_waveAmplitude * bodyMass);
                    body->SetForce(body->GetForce() + waveForce);
                }
                else
                {
                    // Bobbing at the surface: vertical only, against the buoyancy gravity
                    ndVector up = m_gravity.Scale(-1.0f);
                    ndFloat32 len2 = up.DotProduct(up).GetScalar();
                    if (len2 > ndFloat32(1.0e-6f))
                    {
                        ndFloat32 invLen = ndFloat32(1.0f / std::sqrt(len2));
                        up = up.Scale(invLen);
                    }

                    ndFloat32 waveScalar = m_waveAmplitude * ndFloat32(std::sin(omegaWave * m_time + phase));

                    ndVector waveForce = up.Scale(waveScalar * bodyMass);
                    body->SetForce(body->GetForce() + waveForce);
                }
            }
        }

        BuoyancyForceTriggerCallback* m_cb; // not owned

        ndVector m_gravity;
        ndFloat32 m_viscosity;
        ndFloat32 m_density;
        ndPlane m_plane;
        bool m_hasPlane;

        ndFloat32 m_time;
        ndFloat32 m_waveAmplitude;
        ndFloat32 m_waveFrequency;
        bool m_submerged;
    };

    // ============================================================
    // BuoyancyForceTriggerCallback (event layer only)
    // ============================================================
    BuoyancyForceTriggerCallback::BuoyancyForceTriggerCallback(Ogre::Real waterToSolidVolumeRatio, Ogre::Real viscosity) : m_waterToSolidVolumeRatio(waterToSolidVolumeRatio), m_viscosity(viscosity)
    {
    }

    void BuoyancyForceTriggerCallback::OnEnter(const Body* visitor)
    {
        // FIX: no longer mutates the visiting body's own collision shape material.
        // Density now lives directly on the trigger volume
        // (OgreNewtBuoyancyTriggerVolume::m_density, set via
        // BuoyancyBody::setWaterToSolidVolumeRatio() - see there), exactly like
        // gravity/viscosity/wave parameters already did. The old approach wrote
        // m_waterToSolidVolumeRatio into the VISITOR's shape material (userParam[0]) - that
        // shape is commonly SHARED/cached across every GameObject using the same mesh, so
        // one object entering water silently overwrote the density for every other object
        // sharing that shape, even ones not currently in any water at all. With two water
        // volumes configured with different WaterToSolidVolumeRatio values and shared
        // shapes, whichever OnEnter() fired last would win for both bodies, for as long as
        // both stayed submerged.
        //
        // Derived classes (PhysicsBuoyancyTriggerCallback) still use OnEnter() purely for
        // the Lua "reactOnEnter" callback - see there.
        (void)visitor;
    }

    void BuoyancyForceTriggerCallback::OnInside(const Body* /*visitor*/)
    {
        // No physics here – ND4 trigger already handles buoyancy.
        // Derived classes (PhysicsBuoyancyTriggerCallback) use this for Lua callbacks only.
    }

    void BuoyancyForceTriggerCallback::OnExit(const Body* /*visitor*/)
    {
        // No physics here either; pure event.
    }

    bool BuoyancyForceTriggerCallback::getDensityOverride(const Body* /*visitor*/, Ogre::Real& /*outDensity*/) const
    {
        // Base: no per-body override available - the trigger volume falls back to its own
        // m_density (WaterToSolidVolumeRatio). Derived classes (e.g. NOWA's
        // PhysicsBuoyancyTriggerCallback) override this to supply true per-body density.
        return false;
    }

    void BuoyancyForceTriggerCallback::update(Ogre::Real)
    {
        // No-op; kept for possible future use.
    }

    void BuoyancyForceTriggerCallback::setWaterToSolidVolumeRatio(Ogre::Real waterToSolidVolumeRatio)
    {
        m_waterToSolidVolumeRatio = waterToSolidVolumeRatio;
    }

    Ogre::Real BuoyancyForceTriggerCallback::getWaterToSolidVolumeRatio() const
    {
        return m_waterToSolidVolumeRatio;
    }

    void BuoyancyForceTriggerCallback::setViscosity(Ogre::Real viscosity)
    {
        m_viscosity = viscosity;
    }

    Ogre::Real BuoyancyForceTriggerCallback::getViscosity() const
    {
        return m_viscosity;
    }

    // ============================================================
    // BuoyancyBody implementation
    // ============================================================
    BuoyancyBody::BuoyancyBody(World* world, Ogre::SceneManager* sceneManager, const CollisionPtr& col, BuoyancyForceTriggerCallback* buoyancyForceTriggerCallback) :
        Body(world, sceneManager, Ogre::SceneMemoryMgrTypes::SCENE_DYNAMIC),
        m_fluidPlane(Ogre::Plane(Ogre::Vector3::UNIT_Y, 0.0f)),
        m_waterToSolidVolumeRatio(1.0f),
        m_viscosity(0.99f),
        m_gravity(Ogre::Vector3(0.0f, -9.81f, 0.0f)),
        m_useRaycastPlane(false),
        m_waveAmplitude(0.0f),
        m_waveFrequency(0.0f),
        m_submerged(false),
        m_triggerBody(nullptr),
        m_buoyancyForceTriggerCallback(buoyancyForceTriggerCallback)
    {
        reCreateTrigger(col);
    }

    BuoyancyBody::~BuoyancyBody()
    {
        if (m_buoyancyForceTriggerCallback)
        {
            delete m_buoyancyForceTriggerCallback;
            m_buoyancyForceTriggerCallback = nullptr;
        }
        m_triggerBody = nullptr;
    }

    void BuoyancyBody::reCreateTrigger(const CollisionPtr& col)
    {
        if (!col || !m_world)
        {
            return;
        }

        ndShapeInstance* srcInst = col->getShapeInstance();
        if (!srcInst && !col->getNewtonCollision())
        {
            return;
        }

        ndShapeInstance shapeCopy = srcInst ? ndShapeInstance(*srcInst) : ndShapeInstance(col->getNewtonCollision());

        auto* newTrigger = new OgreNewtBuoyancyTriggerVolume(m_buoyancyForceTriggerCallback);

        // capture config values
        const Ogre::Vector3 gravity = m_gravity;
        const Ogre::Real viscosity = m_viscosity;
        // FIX: m_waterToSolidVolumeRatio was previously never captured/reapplied here, so a
        // freshly (re-)created trigger (e.g. via reCreateCollision()) fell back to
        // OgreNewtBuoyancyTriggerVolume's constructor default (0.9) instead of whatever
        // density had actually been configured, until something else happened to call
        // setWaterToSolidVolumeRatio() again afterwards.
        const Ogre::Real waterToSolidVolumeRatio = m_waterToSolidVolumeRatio;
        const Ogre::Real waveAmplitude = m_waveAmplitude;
        const Ogre::Real waveFrequency = m_waveFrequency;
        const bool useRaycast = m_useRaycastPlane;
        const Ogre::Plane fluidPlane = m_fluidPlane;
        const bool submerged = m_submerged;

        if (!m_bodyNotifyPtr)
        {
            m_bodyNotifyPtr = ndSharedPtr<ndBodyNotify>(new BodyNotify(this));
        }

        ndSharedPtr<ndBody> oldBodyPtr = m_bodyPtr; // keep old body alive in lambda
        m_bodyPtr = ndSharedPtr<ndBody>(newTrigger);
        m_triggerBody = newTrigger;

        m_world->enqueuePhysicsAndWait(
            [this, newTrigger, oldBodyPtr, shapeCopy, gravity, viscosity, waterToSolidVolumeRatio, waveAmplitude, waveFrequency, useRaycast, fluidPlane, submerged](World& w) mutable
            {
                if (oldBodyPtr)
                {
                    (*oldBodyPtr)->GetNotifyCallback() = ndSharedPtr<ndBodyNotify>();
                    w.destroyBody(std::move(oldBodyPtr)); // SharedPtr — correct
                }

                newTrigger->SetGravity(ndVector((ndFloat32)gravity.x, (ndFloat32)gravity.y, (ndFloat32)gravity.z, 0.0f));
                newTrigger->SetViscosity((ndFloat32)viscosity);
                newTrigger->SetDensity((ndFloat32)waterToSolidVolumeRatio);
                newTrigger->SetWaveAmplitude((ndFloat32)waveAmplitude);
                newTrigger->SetWaveFrequency((ndFloat32)waveFrequency);
                newTrigger->SetSubmerged(submerged);
                if (!useRaycast)
                {
                    ndVector n((ndFloat32)fluidPlane.normal.x, (ndFloat32)fluidPlane.normal.y, (ndFloat32)fluidPlane.normal.z, 0.0f);
                    newTrigger->SetPlane(ndPlane(n, (ndFloat32)fluidPlane.d));
                }
                else
                {
                    newTrigger->ClearPlane();
                }

                newTrigger->SetMatrix(ndGetIdentityMatrix());
                newTrigger->SetCollisionShape(shapeCopy);
                newTrigger->SetNotifyCallback(m_bodyNotifyPtr);
                m_isInWorld = true;
                w.addBody(m_bodyPtr);
            });
    }

    void BuoyancyBody::setUseRaycastPlane(bool useRaycast)
    {
        m_useRaycastPlane = useRaycast;

        if (auto* trigger = static_cast<OgreNewtBuoyancyTriggerVolume*>(m_triggerBody))
        {
            if (m_useRaycastPlane)
            {
                // Switch to auto-plane mode
                trigger->ClearPlane();
            }
            else
            {
                // Reapply current m_fluidPlane as fixed plane
                const Ogre::Plane& fp = m_fluidPlane;
                ndVector n((ndFloat32)fp.normal.x, (ndFloat32)fp.normal.y, (ndFloat32)fp.normal.z, 0.0f);
                ndFloat32 d = (ndFloat32)fp.d;
                ndPlane plane(n, d);
                trigger->SetPlane(plane);
            }
        }
    }

    bool BuoyancyBody::getUseRaycastPlane() const
    {
        return m_useRaycastPlane;
    }

    void BuoyancyBody::setFluidPlane(const Ogre::Plane& fluidPlane)
    {
        m_fluidPlane = fluidPlane;
        m_useRaycastPlane = false; // explicit plane: turn off raycast mode

        if (auto* trigger = static_cast<OgreNewtBuoyancyTriggerVolume*>(m_triggerBody))
        {
            ndVector n((ndFloat32)fluidPlane.normal.x, (ndFloat32)fluidPlane.normal.y, (ndFloat32)fluidPlane.normal.z, 0.0f);
            ndFloat32 d = (ndFloat32)fluidPlane.d;
            ndPlane plane(n, d);
            trigger->SetPlane(plane);
        }
    }

    Ogre::Plane BuoyancyBody::getFluidPlane() const
    {
        return m_fluidPlane;
    }

    void BuoyancyBody::setWaterToSolidVolumeRatio(Ogre::Real waterToSolidVolumeRatio)
    {
        m_waterToSolidVolumeRatio = waterToSolidVolumeRatio;

        if (m_buoyancyForceTriggerCallback)
        {
            m_buoyancyForceTriggerCallback->setWaterToSolidVolumeRatio(waterToSolidVolumeRatio);
        }

        // FIX: this was previously the only setter among setViscosity/setGravity/
        // setWaveAmplitude/setWaveFrequency below that did NOT also push its value
        // straight to m_triggerBody. As a result, the value actually used in the physics
        // calculation (OgreNewtBuoyancyTriggerVolume::applyBuoyancy(), via m_density) only
        // ever got set indirectly through BuoyancyForceTriggerCallback::OnEnter() writing
        // into the visiting body's own (commonly shared/cached) collision shape material -
        // fragile, and wrong whenever that shape is shared across multiple GameObjects, or
        // multiple water volumes with different ratios are in play. Pushing directly here
        // matches every sibling setter and makes the value correct immediately, even
        // before any body has ever entered the trigger.
        if (auto* trigger = static_cast<OgreNewtBuoyancyTriggerVolume*>(m_triggerBody))
        {
            trigger->SetDensity((ndFloat32)waterToSolidVolumeRatio);
        }
    }

    Ogre::Real BuoyancyBody::getWaterToSolidVolumeRatio() const
    {
        return m_waterToSolidVolumeRatio;
    }

    void BuoyancyBody::setViscosity(Ogre::Real viscosity)
    {
        m_viscosity = viscosity;

        if (m_buoyancyForceTriggerCallback)
        {
            m_buoyancyForceTriggerCallback->setViscosity(viscosity);
        }

        if (auto* trigger = static_cast<OgreNewtBuoyancyTriggerVolume*>(m_triggerBody))
        {
            trigger->SetViscosity((ndFloat32)viscosity);
        }
    }

    Ogre::Real BuoyancyBody::getViscosity() const
    {
        return m_viscosity;
    }

    void BuoyancyBody::setGravity(const Ogre::Vector3& gravity)
    {
        m_gravity = gravity;

        if (auto* trigger = static_cast<OgreNewtBuoyancyTriggerVolume*>(m_triggerBody))
        {
            trigger->SetGravity(ndVector((ndFloat32)gravity.x, (ndFloat32)gravity.y, (ndFloat32)gravity.z, 0.0f));
        }
    }

    Ogre::Vector3 BuoyancyBody::getGravity() const
    {
        return m_gravity;
    }

    void BuoyancyBody::setWaveAmplitude(Ogre::Real waveAmplitude)
    {
        m_waveAmplitude = waveAmplitude;

        if (auto* trigger = static_cast<OgreNewtBuoyancyTriggerVolume*>(m_triggerBody))
        {
            trigger->SetWaveAmplitude((ndFloat32)waveAmplitude);
        }
    }

    Ogre::Real BuoyancyBody::getWaveAmplitude() const
    {
        return m_waveAmplitude;
    }

    void BuoyancyBody::setWaveFrequency(Ogre::Real waveFrequency)
    {
        m_waveFrequency = waveFrequency;

        if (auto* trigger = static_cast<OgreNewtBuoyancyTriggerVolume*>(m_triggerBody))
        {
            trigger->SetWaveFrequency((ndFloat32)waveFrequency);
        }
    }

    Ogre::Real BuoyancyBody::getWaveFrequency() const
    {
        return m_waveFrequency;
    }

    void BuoyancyBody::setSubmerged(bool submerged)
    {
        m_submerged = submerged;

        if (auto* trigger = static_cast<OgreNewtBuoyancyTriggerVolume*>(m_triggerBody))
        {
            trigger->SetSubmerged(submerged);
        }
    }

    bool BuoyancyBody::getSubmerged() const
    {
        return m_submerged;
    }

    BuoyancyForceTriggerCallback* BuoyancyBody::getTriggerCallback() const
    {
        return m_buoyancyForceTriggerCallback;
    }

    void BuoyancyBody::update(Ogre::Real dt)
    {
        if (m_buoyancyForceTriggerCallback)
        {
            m_buoyancyForceTriggerCallback->update(dt);
        }
    }

} // namespace OgreNewt
