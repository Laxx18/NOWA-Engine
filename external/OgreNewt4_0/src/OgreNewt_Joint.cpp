#include "OgreNewt_Stdafx.h"
#include "OgreNewt_Joint.h"
#include "OgreNewt_Body.h"
#include "OgreNewt_BodyNotify.h"
#include "OgreNewt_World.h"
#include <float.h>

using namespace OgreNewt;

namespace
{
    // Find the ndWorld* that owns our joint by walking via BodyNotify -> OgreNewt::Body -> World
    ndWorld* getNdWorldFromJoint(ndJointBilateralConstraint* jnt)
    {
        if (!jnt)
        {
            return nullptr;
        }

        auto tryBody = [](ndBodyKinematic* nbody) -> ndWorld*
        {
            if (!nbody)
            {
                return nullptr;
            }

            auto notifyPtr = nbody->GetNotifyCallback();
            if (!notifyPtr)
            {
                return nullptr;
            }

            if (auto* ogreNotify = dynamic_cast<OgreNewt::BodyNotify*>(*notifyPtr))
            {
                if (auto* ogreBody = ogreNotify->GetOgreNewtBody())
                {
                    if (auto* ogreWorld = ogreBody->getWorld())
                    {
                        return ogreWorld->getNewtonWorld();
                    }
                }
            }

            return nullptr;
        };

        if (auto* w = tryBody(jnt->GetBody0()))
        {
            return w;
        }
        if (auto* w = tryBody(jnt->GetBody1()))
        {
            return w;
        }
        return nullptr;
    }
}

Joint::Joint() : m_jointPtr(), m_stiffness(1.0f), m_world(nullptr)
{
}

Joint::~Joint()
{
    // Take ownership out of the members in a way that does not rely on ndSharedPtr
    // having a move constructor (ND4's ndSharedPtr declares a copy ctor and a
    // destructor, which suppresses the implicit move ctor -- std::move would
    // silently degrade to a copy and leave m_jointPtr alive).
    OgreNewt::World* const world = m_world;
    ndSharedPtr<ndJointBilateralConstraint> jointPtr(m_jointPtr);

    m_world = nullptr;
    m_jointPtr = ndSharedPtr<ndJointBilateralConstraint>();

    if (nullptr == world || nullptr == *jointPtr)
    {
        return;
    }

    // Use the blocking variant here as well. A fire-and-forget removal can be
    // executed AFTER a subsequent reconnect has already created the replacement
    // joint on the same bodies, which corrupts the world's joint list.
    world->enqueuePhysicsAndWait(
        [jointPtr](OgreNewt::World& w) mutable
        {
            if (nullptr != *jointPtr && (*jointPtr)->IsInWorld())
            {
                w.destroyJoint(jointPtr);
            }
            jointPtr = ndSharedPtr<ndJointBilateralConstraint>();
        });
}

void Joint::destroyJoint(OgreNewt::World*)
{
    // Idempotent by construction: both members are cleared before anything else
    // happens, so a following destructor call becomes a no-op.
    OgreNewt::World* const world = m_world;
    ndSharedPtr<ndJointBilateralConstraint> jointPtr(m_jointPtr);

    m_world = nullptr;
    m_jointPtr = ndSharedPtr<ndJointBilateralConstraint>();

    if (nullptr == world || nullptr == *jointPtr)
    {
        return;
    }

    world->enqueuePhysicsAndWait(
        [jointPtr](OgreNewt::World& w) mutable
        {
            if (nullptr != *jointPtr && (*jointPtr)->IsInWorld())
            {
                w.destroyJoint(jointPtr);
            }
            jointPtr = ndSharedPtr<ndJointBilateralConstraint>();
        });
}

void Joint::setSolverModel(ndJointBilateralSolverModel solverModel)
{
    if (nullptr == *m_jointPtr)
    {
        return;
    }

    if (nullptr == m_world)
    {
        (*m_jointPtr)->SetSolverModel(solverModel);
        return;
    }

    // On the physics side: ndWorld::AddJoint marks the skeleton list dirty only for a joint that already is a skeleton joint,
    // ndWorld::RemoveJoint only for one that still is one. Remove with the old model, add with the new one, then the skeletons
    // are rebuilt in the next update in both directions.
    ndSharedPtr<ndJointBilateralConstraint> jointPtr(m_jointPtr);
    m_world->enqueuePhysicsAndWait(
        [jointPtr, solverModel](OgreNewt::World& w) mutable
        {
            ndJointBilateralConstraint* const joint = *jointPtr;
            if (nullptr == joint || solverModel == joint->GetSolverModel())
            {
                jointPtr = ndSharedPtr<ndJointBilateralConstraint>();
                return;
            }

            const bool inWorld = joint->IsInWorld();
            if (true == inWorld)
            {
                w.destroyJoint(jointPtr);
            }

            joint->SetSolverModel(solverModel);

            if (true == inWorld)
            {
                w.addJoint(jointPtr);
            }
            jointPtr = ndSharedPtr<ndJointBilateralConstraint>();
        });
}

void Joint::SetSupportJoint(OgreNewt::World* world, ndSharedPtr<ndJointBilateralConstraint> jointPtr)
{
    m_world = world;
    m_jointPtr = std::move(jointPtr);

    if (!m_world || !m_jointPtr)
    {
        return;
    }

    m_world->enqueuePhysicsAndWait(
        [this](OgreNewt::World& w)
        {
            w.addJoint(m_jointPtr);
        });
}

// ----------------- Pending row API (public wrapper methods) -----------------

void Joint::addLinearRow(const Ogre::Vector3& pt0, const Ogre::Vector3& pt1, const Ogre::Vector3& dir) const
{
    PendingRow row;
    row.type = PendingRow::LINEAR;
    row.p0 = ndVector(pt0.x, pt0.y, pt0.z, ndFloat32(1.0f));
    row.p1 = ndVector(pt1.x, pt1.y, pt1.z, ndFloat32(1.0f));
    row.dir = ndVector(dir.x, dir.y, dir.z, ndFloat32(0.0f));
    // default params: stiffness==-1 means "not set"
    m_pendingRows.push_back(row);
}

void Joint::addAngularRow(Ogre::Radian relativeAngleError, const Ogre::Vector3& dir) const
{
    PendingRow row;
    row.type = PendingRow::ANGULAR;
    row.dir = ndVector(dir.x, dir.y, dir.z, ndFloat32(0.0f));
    row.relAngle = ndFloat32(relativeAngleError.valueRadians());
    m_pendingRows.push_back(row);
}

void Joint::addGeneralRow(const Ogre::Vector3& linear0, const Ogre::Vector3& angular0, const Ogre::Vector3& linear1, const Ogre::Vector3& angular1) const
{
    PendingRow row;
    row.type = PendingRow::GENERAL;
    row.linear0 = ndVector(linear0.x, linear0.y, linear0.z, ndFloat32(0.0f));
    row.angular0 = ndVector(angular0.x, angular0.y, angular0.z, ndFloat32(0.0f));
    row.linear1 = ndVector(linear1.x, linear1.y, linear1.z, ndFloat32(0.0f));
    row.angular1 = ndVector(angular1.x, angular1.y, angular1.z, ndFloat32(0.0f));
    m_pendingRows.push_back(row);
}

void Joint::setRowStiffness(Ogre::Real stiffness) const
{
    if (!m_pendingRows.empty())
    {
        m_pendingRows.back().stiffness = ndFloat32(stiffness);
    }
}

void Joint::setRowAcceleration(Ogre::Real accel) const
{
    if (!m_pendingRows.empty())
    {
        m_pendingRows.back().accel = ndFloat32(accel);
    }
}

void Joint::setRowSpringDamper(Ogre::Real stiffness, Ogre::Real springK, Ogre::Real springD) const
{
    if (!m_pendingRows.empty())
    {
        m_pendingRows.back().stiffness = ndFloat32(stiffness);
        m_pendingRows.back().springK = ndFloat32(springK);
        m_pendingRows.back().springD = ndFloat32(springD);
    }
}

// ----------------- applyPendingRows: called from ND joint's JacobianDerivative -----------------
void Joint::applyPendingRows(ndConstraintDescritor& desc)
{
    if (!m_jointPtr)
    {
        return;
    }

    // iterate over pending rows and add them into the ND descriptor using ND4 helper methods
    for (const PendingRow& row : m_pendingRows)
    {
        switch (row.type)
        {
        case PendingRow::LINEAR:
        {
            m_jointPtr->AddLinearRowJacobian(desc, row.p0, row.p1, row.dir);
            m_jointPtr->SetLowerFriction(desc, row.springK);
            m_jointPtr->SetHighFriction(desc, row.springD);
            break;
        }
        case PendingRow::ANGULAR:
        {
            // call ND4 helper to add angular row:
            m_jointPtr->AddAngularRowJacobian(desc, row.dir, row.relAngle);

            // set per-row params similarly (see comment above)
            break;
        }

        case PendingRow::GENERAL:
        {
            // ND4 may expose a general jacobian adder; if not, create three linear+three angular rows manually:
            // But we try a direct jacobian adder here if exists:
            // If ND4 does not have an AddGeneralRowJacobian, fall back to adding rows separately:

            // fallback: add linear row with direction = linear0? It's complicated — better to add explicit helper if ND4 provides it.
            // As a safe fallback we add three linear rows using linear0..linear1 vectors as jacobian.
            // NOTE: this fallback is simplistic. Adjust per your needs.
            m_jointPtr->AddLinearRowJacobian(desc, row.linear0, row.linear1, row.linear0); // placeholder usage
            // and angular rows:
            m_jointPtr->AddAngularRowJacobian(desc, row.angular0, ndFloat32(0.0f));
            break;
        }
        }
    }

    m_jointPtr->SetDiagonalRegularizer(desc, static_cast<ndFloat32>(m_stiffness));

    // done with pending rows for this Jacobian pass
    m_pendingRows.clear();
}

// ----------------- sample destruct callback (no-op placeholder) -----------------
void Joint::destructorCallback(const ndJointBilateralConstraint* /*me*/)
{
    // If ND4 supports user-data -> wrapper mapping, use that to cleanup wrapper pointers.
    // Left intentionally blank for now.
}

void Joint::setCollisionState(int state) const
{
    if (nullptr == *m_jointPtr)
    {
        // The joint may already have been released (disconnect) while the
        // component still pushes collision state changes.
        return;
    }

    m_jointPtr->SetCollidable(0 != state);
}

int Joint::getCollisionState() const
{
    if (nullptr == *m_jointPtr)
    {
        return 0;
    }

    return m_jointPtr->IsCollidable() ? 1 : 0;
}

Ogre::Real Joint::getStiffness() const
{
    return m_stiffness;
}

void Joint::setStiffness(Ogre::Real stiffness) const
{
    m_stiffness = stiffness;
}

void Joint::setBodyMassScale(Ogre::Real, Ogre::Real)
{
    // no-op in ND4; left for API compatibility
}

void Joint::setJointForceCalculation(bool)
{
    // ND4 always computes forces; keep for backward compatibility
}

OgreNewt::Body* Joint::getBody0() const
{
    if (!m_jointPtr)
    {
        return nullptr;
    }

    if (auto* body = m_jointPtr->GetBody0())
    {
        auto notifyPtr = body->GetNotifyCallback();
        if (notifyPtr)
        {
            if (auto* bodyNotify = dynamic_cast<OgreNewt::BodyNotify*>(*notifyPtr))
            {
                return bodyNotify->GetOgreNewtBody();
            }
        }
    }

    return nullptr;
}

OgreNewt::Body* Joint::getBody1() const
{
    if (!m_jointPtr)
    {
        return nullptr;
    }

    if (auto* body = m_jointPtr->GetBody1())
    {
        auto notifyPtr = body->GetNotifyCallback();
        if (notifyPtr)
        {
            if (auto* bodyNotify = dynamic_cast<OgreNewt::BodyNotify*>(*notifyPtr))
            {
                return bodyNotify->GetOgreNewtBody();
            }
        }
    }

    return nullptr;
}

void Joint::setRowMinimumFriction(Ogre::Real friction) const
{
    if (!m_pendingRows.empty())
    {
        m_pendingRows.back().springK = static_cast<ndFloat32>(friction); // reuse param for lower friction
    }
}

void Joint::setRowMaximumFriction(Ogre::Real friction) const
{
    if (!m_pendingRows.empty())
    {
        m_pendingRows.back().springD = static_cast<ndFloat32>(friction); // reuse param for upper friction
    }
}

Ogre::Vector3 Joint::getForce0() const
{
    if (!m_jointPtr)
    {
        return Ogre::Vector3::ZERO;
    }

    const ndVector f = m_jointPtr->GetForceBody0();
    return Ogre::Vector3(f.m_x, f.m_y, f.m_z);
}

Ogre::Vector3 Joint::getTorque0() const
{
    if (!m_jointPtr)
    {
        return Ogre::Vector3::ZERO;
    }

    const ndVector t = m_jointPtr->GetTorqueBody0();
    return Ogre::Vector3(t.m_x, t.m_y, t.m_z);
}

Ogre::Vector3 Joint::getForce1() const
{
    if (!m_jointPtr)
    {
        return Ogre::Vector3::ZERO;
    }

    const ndVector f = m_jointPtr->GetForceBody1();
    return Ogre::Vector3(f.m_x, f.m_y, f.m_z);
}

Ogre::Vector3 Joint::getTorque1() const
{
    if (!m_jointPtr)
    {
        return Ogre::Vector3::ZERO;
    }

    const ndVector t = m_jointPtr->GetTorqueBody1();
    return Ogre::Vector3(t.m_x, t.m_y, t.m_z);
}

// ----------------- CustomJoint: construct ND joint and pass owner pointer -----------------
CustomJoint::CustomJoint(unsigned int maxDOF, const Body* child, const Body* parent) : m_maxDOF(maxDOF), m_body0(child), m_body1(parent)
{
    ndBodyKinematic* b0 = nullptr;
    ndBodyKinematic* b1 = nullptr;

    if (child)
    {
        b0 = const_cast<ndBodyKinematic*>(child->getNewtonBody());
    }
    if (parent)
    {
        b1 = const_cast<ndBodyKinematic*>(parent->getNewtonBody());
    }

    // build an identity frame
    const ndMatrix frame(ndGetIdentityMatrix());

    // create our custom ND joint that calls back into this wrapper
    OgreNewtUserJoint* ujoint = new OgreNewtUserJoint(m_maxDOF, frame, b0, b1, this);
    SetSupportJoint(child->getWorld(), ujoint);

    // You must add this joint to the ND world if your world expects to own it,
    // e.g. world->AddJoint(ndSharedPtr<ndJointBilateralConstraint>(ujoint));
    // How you handle lifetime depends on your World integration.
}

CustomJoint::~CustomJoint()
{
    // cleanup is handled by world or owner depending on your integration.
}

void CustomJoint::pinAndDirToLocal(const Ogre::Vector3& pinpt, const Ogre::Vector3& pindir, Ogre::Quaternion& localOrient0, Ogre::Vector3& localPos0, Ogre::Quaternion& localOrient1, Ogre::Vector3& localPos1) const
{
    if (!m_body0 || !m_body1)
    {
        return;
    }

    Ogre::Vector3 pos0, pos1;
    Ogre::Quaternion ori0, ori1;
    m_body0->getPositionOrientation(pos0, ori0);
    m_body1->getPositionOrientation(pos1, ori1);

    // Global pin frame
    Ogre::Quaternion globalOrient = grammSchmidt(pindir);
    Ogre::Vector3 globalPos = pinpt;

    // Convert to local
    localOrient0 = ori0.Inverse() * globalOrient;
    localPos0 = ori0.Inverse() * (globalPos - pos0);

    localOrient1 = ori1.Inverse() * globalOrient;
    localPos1 = ori1.Inverse() * (globalPos - pos1);
}

void CustomJoint::localToGlobal(const Ogre::Quaternion& localOrient, const Ogre::Vector3& localPos, Ogre::Quaternion& globalOrient, Ogre::Vector3& globalPos, int bodyIndex) const
{
    const OgreNewt::Body* body = (bodyIndex == 0) ? m_body0 : m_body1;
    if (!body)
    {
        return;
    }

    Ogre::Vector3 pos;
    Ogre::Quaternion ori;
    body->getPositionOrientation(pos, ori);

    globalOrient = ori * localOrient;
    globalPos = pos + ori * localPos;
}

void CustomJoint::localToGlobalVisual(const Ogre::Quaternion& localOrient, const Ogre::Vector3& localPos, Ogre::Quaternion& globalOrient, Ogre::Vector3& globalPos, int bodyIndex) const
{
    // Identical to localToGlobal, but could include visual offset or scale correction if needed
    localToGlobal(localOrient, localPos, globalOrient, globalPos, bodyIndex);
}

void CustomJoint::globalToLocal(const Ogre::Quaternion& globalOrient, const Ogre::Vector3& globalPos, Ogre::Quaternion& localOrient, Ogre::Vector3& localPos, int bodyIndex) const
{
    const OgreNewt::Body* body = (bodyIndex == 0) ? m_body0 : m_body1;
    if (!body)
    {
        return;
    }

    Ogre::Vector3 pos;
    Ogre::Quaternion ori;
    body->getPositionOrientation(pos, ori);

    localOrient = ori.Inverse() * globalOrient;
    localPos = ori.Inverse() * (globalPos - pos);
}

Ogre::Quaternion CustomJoint::grammSchmidt(const Ogre::Vector3& pin) const
{
    // front is the primary axis
    Ogre::Vector3 front = pin;
    front.normalise();

    // pick a helper vector that is not parallel to front
    Ogre::Vector3 helper = Ogre::Vector3::UNIT_Y;
    if (fabs(front.dotProduct(helper)) > 0.99f) // nearly parallel -> use X instead
    {
        helper = Ogre::Vector3::UNIT_X;
    }

    // compute right and up to form an orthonormal basis
    Ogre::Vector3 right = front.crossProduct(helper);
    right.normalise();

    Ogre::Vector3 up = right.crossProduct(front);
    up.normalise();

    // Build matrix from axes and convert to quaternion
    Ogre::Matrix3 mat;
    mat.FromAxes(front, up, right); // same order used in original code
    Ogre::Quaternion quat;
    quat.FromRotationMatrix(mat);
    return quat;
}