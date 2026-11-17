/**
 * File: MovableText.cpp
 *
 * Ported from v1 geometry to Ogre-Next v2 VAO.
 *
 * Key design decisions:
 *  - MovableText is both MovableObject and Renderable (mRenderables.push_back(this)).
 *  - VAO is stored in Renderable::mVaoPerLod (the base class member that Ogre's
 *    calculateHashFor checks via getVaos()). Do NOT use a custom mVaos array —
 *    Ogre ignores it and always reads mVaoPerLod.
 *  - _updateHlmsMacroblock() and setDatablock() are called only at the END of
 *    _setupGeometry(), after the VAO is in mVaoPerLod. This guarantees that
 *    calculateHashFor() takes the V2 path and never calls getRenderOperation().
 *  - getRenderOperation() throws like ManualObject2 — it is never reached in
 *    normal operation.
 *  - getWorldTransforms() is verbatim from original — billboard via world matrix
 *    override, parent node is never rotated.
 *  - _notifyAttached() triggers _setupGeometry() on first attach.
 *  - Colour via HlmsUnlitDatablock::setColour() — no per-vertex colour buffer.
 */

#include "NOWAPrecompiled.h"
#include "MovableText.h"
#include "OgreHlms.h"
#include "OgreHlmsManager.h"
#include "OgreHlmsUnlitDatablock.h"
#include "OgreMeshManager2.h"
#include "Vao/OgreVaoManager.h"
#include "Vao/OgreVertexArrayObject.h"

#define UV_MIN 0.0f
#define UV_MAX 1.0f
#define UV_RANGE (UV_MAX - UV_MIN)

namespace
{
    Ogre::String sMovableTextType = "MovableText";
}

namespace NOWA
{

    // ============================================================================
    //  Constructor / Destructor
    // ============================================================================

    MovableText::MovableText(Ogre::IdType id, Ogre::ObjectMemoryManager* objectMemoryManager, Ogre::SceneManager* sceneManager, const Ogre::NameValuePairList* params) :
        Ogre::MovableObject(id, objectMemoryManager, sceneManager, 213 /*(RENDER_QUEUE_V2_TRANSPARENT)*/),
        mpCam(nullptr),
        mpFont(nullptr),
        mpHlmsDatablock(nullptr),
        mName(""),
        mCaption(" "),
        mFontName("BlueHighway"),
        mCharHeight(1.0f),
        mColor(Ogre::ColourValue::White),
        mSpaceWidth(0.0f),
        mNeedUpdate(true),
        mOnTop(false),
        mHorizontalAlignment(H_LEFT),
        mVerticalAlignment(V_BELOW),
        mGlobalTranslation(Ogre::Vector3::ZERO),
        mLocalTranslation(Ogre::Vector3::ZERO),
        mOrientationOverride(Ogre::Quaternion::IDENTITY),
        mUseOrientationOverride(false),
        yOffset(0.0f),
        mWantVisible(false),
        mVaoManager(nullptr)
    {
        if (params)
        {
            auto ni = params->find("name");
            if (ni != params->end())
            {
                mName = ni->second;
            }

            ni = params->find("caption");
            if (ni != params->end())
            {
                mCaption = ni->second;
            }

            ni = params->find("fontName");
            if (ni != params->end())
            {
                mFontName = ni->second;
            }
        }

        assert(!mName.empty() && "Trying to create MovableText without name");

        mVaoManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getVaoManager();

        this->setFontName(mFontName);
        this->setCastShadows(false);

        // Register as renderable so SceneManager finds it — same as original
        mRenderables.push_back(this);
    }

    MovableText::~MovableText()
    {
        _destroyGeometry();

        if (mpHlmsDatablock)
        {
            this->_setNullDatablock();
            mpHlmsDatablock->getCreator()->destroyDatablock(mpHlmsDatablock->getName());
            mpHlmsDatablock = nullptr;
        }
    }

    // ============================================================================
    //  VAO cleanup — clears mVaoPerLod (base class member Ogre reads via getVaos)
    // ============================================================================

    void MovableText::_destroyGeometry()
    {
        if (!mVaoPerLod[Ogre::VpNormal].empty())
        {
            Ogre::VertexArrayObject* vao = mVaoPerLod[Ogre::VpNormal][0];
            Ogre::VertexBufferPackedVec vbVec = vao->getVertexBuffers();
            mVaoManager->destroyVertexArrayObject(vao);
            for (auto* vb : vbVec)
            {
                mVaoManager->destroyVertexBuffer(vb);
            }
            mVaoPerLod[Ogre::VpNormal].clear();
            mVaoPerLod[Ogre::VpShadow].clear();
        }
    }

    // ============================================================================
    //  Macroblock
    // ============================================================================

    void MovableText::_updateHlmsMacroblock()
    {
        assert(mpHlmsDatablock);
        Ogre::HlmsMacroblock mb;
        mb.mCullMode = Ogre::CULL_NONE;
        mb.mDepthCheck = !mOnTop;
        mb.mDepthBiasConstant = 1.0f;
        mb.mDepthBiasSlopeScale = 1.0f;
        mb.mDepthWrite = mOnTop;
        const Ogre::HlmsMacroblock* hlmsMb = Ogre::Root::getSingletonPtr()->getHlmsManager()->getMacroblock(mb);
        mpHlmsDatablock->setMacroblock(*hlmsMb);
    }

    // ============================================================================
    //  Font / datablock
    // ============================================================================

    void MovableText::setFontName(const Ogre::String& fontName)
    {
        Ogre::String hlmsDatablockName = mName + "Datablock";

        Ogre::HlmsDatablock* currentDatablock = Ogre::Root::getSingletonPtr()->getHlmsManager()->getDatablockNoDefault(hlmsDatablockName);
        if (nullptr != currentDatablock)
        {
            currentDatablock->getCreator()->destroyDatablock(currentDatablock->getName());
        }

        if (mFontName != fontName || !mpHlmsDatablock || !mpFont)
        {
            mFontName = fontName;

            mpFont = static_cast<Ogre::Font*>(Ogre::FontManager::getSingleton().getByName(mFontName).getPointer());
            if (!mpFont)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage("[MovableText]: Could not find font " + fontName);
                throw Ogre::Exception(Ogre::Exception::ERR_ITEM_NOT_FOUND, "Could not find font " + fontName, "MovableText::setFontName");
            }
            mpFont->load();

            if (nullptr != mpHlmsDatablock)
            {
                mpHlmsDatablock->getCreator()->destroyDatablock(mpHlmsDatablock->getName());
                mpHlmsDatablock = nullptr;
            }

            Ogre::HlmsDatablock* fontDatablock = mpFont->getHlmsDatablock();
            const Ogre::HlmsBlendblock* hlmsBlendblock = Ogre::Root::getSingleton().getHlmsManager()->getBlendblock(*fontDatablock->getBlendblock());

            mpHlmsDatablock = fontDatablock->getCreator()->createDatablock(hlmsDatablockName, hlmsDatablockName, Ogre::HlmsMacroblock(), *hlmsBlendblock, Ogre::HlmsParamVec(), false);

            reinterpret_cast<Ogre::HlmsUnlitDatablock*>(mpHlmsDatablock)->setUseColour(true);
            reinterpret_cast<Ogre::HlmsUnlitDatablock*>(mpHlmsDatablock)->setTexture(0, reinterpret_cast<Ogre::HlmsUnlitDatablock*>(fontDatablock)->getTexture(0));
            reinterpret_cast<Ogre::HlmsUnlitDatablock*>(mpHlmsDatablock)->setTextureSwizzle(0, Ogre::HlmsUnlitDatablock::R_MASK, Ogre::HlmsUnlitDatablock::R_MASK, Ogre::HlmsUnlitDatablock::R_MASK, Ogre::HlmsUnlitDatablock::G_MASK);

            // Do NOT call _updateHlmsMacroblock() or setDatablock() here.
            // Both trigger flushRenderables() -> calculateHashFor() -> getVaos().
            // mVaoPerLod is empty at this point — Ogre would fall into the V1 path
            // and call getRenderOperation(), crashing. Both calls are deferred to
            // _setupGeometry() where mVaoPerLod is populated first.
            mNeedUpdate = true;
        }
    }

    // ============================================================================
    //  Geometry rebuild
    // ============================================================================

    void MovableText::setVisibleRequested(bool visible)
    {
        mWantVisible = visible;

        // Only actually apply "visible" if there is real geometry/datablock right
        // now (getDatablock() comes from the base Renderable, set only at the end
        // of a successful _setupGeometry() run). Otherwise stay hidden - once
        // _setupGeometry() succeeds later (real caption arrives), it re-applies
        // mWantVisible itself, see below. This means callers never again need to
        // remember "don't call setVisible(true) before geometry exists" - it's
        // enforced here, once, for everyone.
        if (true == visible && nullptr == this->getDatablock())
        {
            return;
        }
        this->setVisible(visible);
    }

    void MovableText::_setupGeometry()
    {
        assert(mpFont);
        assert(mpHlmsDatablock);
        assert(mVaoManager);

        // ── Build CPU vertex data: float3 pos + float2 uv (5 floats/vert) ────
        std::vector<float> cpuVerts;
        cpuVerts.reserve(mCaption.size() * 6u * 5u);

        float left = UV_MIN;
        float top = UV_MAX;

        Ogre::Real spaceWidth = mSpaceWidth;
        if (spaceWidth == 0.0f)
        {
            spaceWidth = mpFont->getGlyphAspectRatio('A') * mCharHeight * UV_RANGE;
        }

        Ogre::Vector3 bmin(std::numeric_limits<float>::max());
        Ogre::Vector3 bmax(-std::numeric_limits<float>::max());
        float maxSqRadius = 0.0f;
        bool first = true;
        size_t actualVerts = 0;

        // Vertical offset — verbatim from original
        Ogre::Real verticalOffset = 0.0f;
        switch (mVerticalAlignment)
        {
        case V_ABOVE:
            verticalOffset = yOffset + (UV_RANGE / 2.0f) * mCharHeight;
            break;
        case V_CENTER:
            verticalOffset = (UV_RANGE / 4.0f) * mCharHeight;
            break;
        case V_BELOW:
            verticalOffset = 0.0f;
            break;
        }
        top += verticalOffset;
        for (auto ch : mCaption)
        {
            if (ch == '\n')
            {
                top += verticalOffset * UV_RANGE;
            }
        }

        auto trackPos = [&](float x, float y)
        {
            Ogre::Vector3 p(x, y, UV_MIN);
            if (first)
            {
                bmin = bmax = p;
                maxSqRadius = p.squaredLength();
                first = false;
            }
            else
            {
                bmin.makeFloor(p);
                bmax.makeCeil(p);
                maxSqRadius = std::max(maxSqRadius, p.squaredLength());
            }
        };

        auto pushVert = [&](float x, float y, float u, float v)
        {
            cpuVerts.push_back(x);
            cpuVerts.push_back(y);
            cpuVerts.push_back(0.0f);
            cpuVerts.push_back(u);
            cpuVerts.push_back(v);
            trackPos(x, y);
            ++actualVerts;
        };

        bool newLine = true;
        Ogre::Real len = 0.0f;

        for (auto it = mCaption.begin(); it != mCaption.end(); ++it)
        {
            if (newLine)
            {
                len = 0.0f;
                for (auto jt = it; jt != mCaption.end() && *jt != '\n'; ++jt)
                {
                    if (*jt == ' ')
                    {
                        len += spaceWidth;
                    }
                    else
                    {
                        len += mpFont->getGlyphAspectRatio((unsigned char)*jt) * mCharHeight * UV_RANGE;
                    }
                }
                newLine = false;
            }

            if (*it == '\n')
            {
                left = UV_MIN;
                top -= mCharHeight * UV_RANGE;
                newLine = true;
                continue;
            }

            if (*it == ' ')
            {
                left += spaceWidth;
                continue;
            }

            const float horiz = mpFont->getGlyphAspectRatio((unsigned char)*it);
            Ogre::Font::UVRect uv = mpFont->getGlyphTexCoords((unsigned char)*it);

            const float xL = (mHorizontalAlignment == H_LEFT) ? left : left - (len / 2.0f);
            const float xR = xL + horiz * mCharHeight * UV_RANGE;
            const float yT = top;
            const float yB = top - mCharHeight * UV_RANGE;

            // tri 0: upper-left, bottom-left, top-right
            pushVert(xL, yT, uv.left, uv.top);
            pushVert(xL, yB, uv.left, uv.bottom);
            pushVert(xR, yT, uv.right, uv.top);
            // tri 1: top-right, bottom-left, bottom-right
            pushVert(xR, yT, uv.right, uv.top);
            pushVert(xL, yB, uv.left, uv.bottom);
            pushVert(xR, yB, uv.right, uv.bottom);

            left += horiz * mCharHeight * UV_RANGE;
        }

        if (actualVerts == 0)
        {
            mNeedUpdate = false;
            // Nothing to render (e.g. empty/whitespace-only caption). Previously this
            // just returned here, leaving the object attached and visible but with
            // mHlmsDatablock (the base Renderable's datablock, set only further down
            // via setDatablock()) still null — RenderQueue::addRenderable() then
            // crashes on a null datablock the moment this object gets queued for
            // rendering. Since there's genuinely no geometry to show, take it out of
            // the render queue entirely instead.
            this->setVisible(false);
            return;
        }

        // ── Upload: reuse the existing GPU buffer whenever it is big enough ──────
        // Attention: Formerly every caption change destroyed the VAO, created a new BT_IMMUTABLE vertex buffer and called setDatablock(),
        // which relinks the renderable and recalculates its Hlms hash. The SpeechBubbleComponent typewriter changes the caption for every
        // revealed character, so that happened dozens of times per speech and made the game hitch whenever a bubble text appeared.
        // Now the vertex buffer is BT_DEFAULT with spare capacity: a caption change is a plain upload() plus a new primitive range.
        bool createdNewVao = true;
        if (false == mVaoPerLod[Ogre::VpNormal].empty())
        {
            Ogre::VertexArrayObject* existingVao = mVaoPerLod[Ogre::VpNormal][0];
            const Ogre::VertexBufferPackedVec& existingBuffers = existingVao->getVertexBuffers();
            if (false == existingBuffers.empty() && Ogre::BT_DEFAULT == existingBuffers[0]->getBufferType() && existingBuffers[0]->getNumElements() >= actualVerts)
            {
                existingBuffers[0]->upload(cpuVerts.data(), 0, actualVerts);
                existingVao->setPrimitiveRange(0, static_cast<Ogre::uint32>(actualVerts));
                createdNewVao = false;
            }
        }

        if (true == createdNewVao)
        {
            // ── Destroy old VAO before rebuilding ─────────────────────────────────
            _destroyGeometry();

            Ogre::VertexElement2Vec elements;
            elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_POSITION));
            elements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT2, Ogre::VES_TEXTURE_COORDINATES));

            // Capacity in steps of 32 characters (6 vertices each), so a growing caption only rarely needs a new buffer
            const size_t vertsPerStep = 6u * 32u;
            const size_t capacity = ((actualVerts + vertsPerStep - 1u) / vertsPerStep) * vertsPerStep;

            Ogre::VertexBufferPacked* vertexBuffer = nullptr;
            try
            {
                vertexBuffer = mVaoManager->createVertexBuffer(elements, capacity, Ogre::BT_DEFAULT, nullptr, false);
                vertexBuffer->upload(cpuVerts.data(), 0, actualVerts);
            }
            catch (Ogre::Exception& e)
            {
                if (nullptr != vertexBuffer)
                {
                    mVaoManager->destroyVertexBuffer(vertexBuffer);
                }
                Ogre::LogManager::getSingletonPtr()->logMessage("[MovableText] createVertexBuffer failed: " + e.getDescription(), Ogre::LML_CRITICAL);
                return;
            }

            // ── Build VAO and store in mVaoPerLod — the base class member that
            //    Ogre::Renderable::getVaos() returns and calculateHashFor() checks. ─
            Ogre::VertexBufferPackedVec vbVec;
            vbVec.push_back(vertexBuffer);

            Ogre::VertexArrayObject* vao = mVaoManager->createVertexArrayObject(vbVec, nullptr, Ogre::OT_TRIANGLE_LIST);
            // Only draw the used part of the buffer
            vao->setPrimitiveRange(0, static_cast<Ogre::uint32>(actualVerts));

            mVaoPerLod[Ogre::VpNormal].push_back(vao);
            mVaoPerLod[Ogre::VpShadow].push_back(vao);
        }

        // ── AABB — verbatim from original ─────────────────────────────────────
        if (first)
        {
            bmin = Ogre::Vector3(0.0f);
            bmax = Ogre::Vector3(1.0f);
        }
        Ogre::Aabb aabb = Ogre::Aabb::newFromExtents(bmin, bmax);
        float radius = Ogre::Math::Sqrt(maxSqRadius);

        mObjectData.mLocalAabb->setFromAabb(aabb, mObjectData.mIndex);
        mObjectData.mWorldAabb->setFromAabb(aabb, mObjectData.mIndex);
        mObjectData.mLocalRadius[mObjectData.mIndex] = radius;
        mObjectData.mWorldRadius[mObjectData.mIndex] = radius;

        // Apply whatever visibility was actually requested (via setVisibleRequested())
        // now that real geometry/datablock exists - not just an unconditional true.
        this->setVisible(mWantVisible);

        // ── mVaoPerLod is now populated — safe to call _updateHlmsMacroblock()
        //    and setDatablock(). calculateHashFor() will take the V2 path because
        //    getVaos(VpNormal) (= mVaoPerLod[VpNormal]) is no longer empty. ────
        //    Only needed for a new VAO or a new datablock (font change). setDatablock() relinks the renderable and recalculates its hash,
        //    which is far too expensive for every caption change. ─
        if (true == createdNewVao || this->getDatablock() != mpHlmsDatablock)
        {
            _updateHlmsMacroblock();
            this->setDatablock(mpHlmsDatablock);
        }
        reinterpret_cast<Ogre::HlmsUnlitDatablock*>(mpHlmsDatablock)->setColour(mColor);

        mNeedUpdate = false;
    }

    // ============================================================================
    //  _notifyAttached — build geometry as soon as we have a parent node
    // ============================================================================

    void MovableText::_notifyAttached(Ogre::Node* parent)
    {
        Ogre::MovableObject::_notifyAttached(parent);

        if (parent && mNeedUpdate && mpFont && mpHlmsDatablock)
        {
            _setupGeometry();
        }
        else if (!parent)
        {
            _destroyGeometry();
        }
    }

    // ============================================================================
    //  _updateRenderQueue — verbatim from original
    // ============================================================================

    void MovableText::_updateRenderQueue(Ogre::RenderQueue* /*queue*/, Ogre::Camera* camera, const Ogre::Camera* /*lodCamera*/)
    {
        if (this->isVisible())
        {
            if (mNeedUpdate)
            {
                this->_setupGeometry();
            }

            mpCam = camera;
        }
    }

    // ============================================================================
    //  getWorldTransforms — verbatim from original
    // ============================================================================

    void MovableText::getWorldTransforms(Ogre::Matrix4* xform) const
    {
        if (false == this->isVisible())
        {
            return;
        }

        // With an override the camera is irrelevant, so mpCam must NOT be required
        // here - otherwise the very first frame (mpCam still null) would leave xform
        // untouched and therefore uninitialised.
        if (false == mUseOrientationOverride && nullptr == mpCam)
        {
            return;
        }

        Ogre::Matrix3 rot3x3, scale3x3 = Ogre::Matrix3::IDENTITY;

        if (true == mUseOrientationOverride)
        {
            mOrientationOverride.ToRotationMatrix(rot3x3);
        }
        else
        {
            mpCam->getDerivedOrientation().ToRotationMatrix(rot3x3);
        }

        Ogre::Vector3 ppos = mParentNode->_getDerivedPosition() + Ogre::Vector3::UNIT_Y * mGlobalTranslation;
        ppos += rot3x3 * mLocalTranslation;

        scale3x3[0][0] = mParentNode->_getDerivedScale().x / 2.0f;
        scale3x3[1][1] = mParentNode->_getDerivedScale().y / 2.0f;
        scale3x3[2][2] = mParentNode->_getDerivedScale().z / 2.0f;

        *xform = Ogre::Matrix4(rot3x3 * scale3x3);
        xform->setTrans(ppos);
    }

    // ============================================================================
    //  getRenderOperation — throws like ManualObject2.
    //  Never reached because mVaoPerLod is always populated before setDatablock()
    //  is called, so calculateHashFor() always takes the V2 path.
    // ============================================================================

    void MovableText::getRenderOperation(Ogre::v1::RenderOperation& /*op*/, bool /*casterPass*/)
    {
        OGRE_EXCEPT(Ogre::Exception::ERR_NOT_IMPLEMENTED,
            "MovableText does not implement getRenderOperation. "
            "Do not place it in a v1-compatible render queue.",
            "MovableText::getRenderOperation");
    }

    // ============================================================================
    //  Public setters — verbatim from original
    // ============================================================================

    void MovableText::setCaption(const Ogre::String& caption)
    {
        if (caption != mCaption)
        {
            mCaption = caption;
            mNeedUpdate = true;
            this->forceUpdate();
        }
    }

    void MovableText::setColor(const Ogre::ColourValue& color)
    {
        if (color != mColor)
        {
            mColor = color;
            if (mpHlmsDatablock)
            {
                reinterpret_cast<Ogre::HlmsUnlitDatablock*>(mpHlmsDatablock)->setColour(mColor);
            }
        }
    }

    void MovableText::setCharacterHeight(Ogre::Real h)
    {
        if (h != mCharHeight)
        {
            mCharHeight = h;
            mNeedUpdate = true;
        }
    }

    void MovableText::setSpaceWidth(Ogre::Real w)
    {
        if (w != mSpaceWidth)
        {
            mSpaceWidth = w;
            mNeedUpdate = true;
        }
    }

    void MovableText::setTextAlignment(const HorizontalAlignment& h, const VerticalAlignment& v)
    {
        if (mHorizontalAlignment != h)
        {
            mHorizontalAlignment = h;
            mNeedUpdate = true;
        }
        if (mVerticalAlignment != v)
        {
            mVerticalAlignment = v;
            mNeedUpdate = true;
        }
    }

    void MovableText::setGlobalTranslation(Ogre::Vector3 t)
    {
        mGlobalTranslation = t;
    }
    void MovableText::setLocalTranslation(Ogre::Vector3 t)
    {
        mLocalTranslation = t;
    }

    void MovableText::showOnTop(bool show)
    {
        if (mOnTop != show && mpHlmsDatablock)
        {
            mOnTop = show;
            // Safe here: showOnTop() is only called after _setupGeometry() has run
            // and mVaoPerLod is already populated.
            _updateHlmsMacroblock();
        }
    }

    void MovableText::setOrientationOverride(const Ogre::Quaternion& orientation)
    {
        // Only affects getWorldTransforms(), no geometry rebuild required.
        mOrientationOverride = orientation;
        mUseOrientationOverride = true;
    }

    void MovableText::clearOrientationOverride()
    {
        mUseOrientationOverride = false;
        mOrientationOverride = Ogre::Quaternion::IDENTITY;
    }

    void MovableText::setTextYOffset(Ogre::Real offset)
    {
        yOffset = offset;
        mNeedUpdate = true;
    }

    void MovableText::forceUpdate(void)
    {
        mNeedUpdate = true;
        _setupGeometry();
    }

    void MovableText::update(Ogre::Real /*dt*/)
    {
    }

    // ============================================================================
    //  Factory
    // ============================================================================

    const Ogre::String& MovableTextFactory::getType() const
    {
        return sMovableTextType;
    }

    Ogre::MovableObject* MovableTextFactory::createInstanceImpl(Ogre::IdType id, Ogre::ObjectMemoryManager* mem, Ogre::SceneManager* sm, const Ogre::NameValuePairList* params)
    {
        return OGRE_NEW MovableText(id, mem, sm, params);
    }

    void MovableTextFactory::destroyInstance(Ogre::MovableObject* obj)
    {
        OGRE_DELETE obj;
    }

} // namespace NOWA