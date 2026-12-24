/**
 * @file llhudeffectlookat.cpp
 * @brief LLHUDEffectLookAt class implementation
 *
 * $LicenseInfo:firstyear=2002&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2010, Linden Research, Inc.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 * Linden Research, Inc., 945 Battery Street, San Francisco, CA  94111  USA
 * $/LicenseInfo$
 */

#include "llviewerprecompiledheaders.h"

#include "llhudeffectlookat.h"

#include "llrender.h"

#include "message.h"
#include "llagent.h"
#include "llagentcamera.h"
#include "llvoavatar.h"
#include "lldrawable.h"
#include "llviewerobjectlist.h"
#include "llviewercontrol.h"
#include "llvoavatarself.h"
#include "llrendersphere.h"
#include "llselectmgr.h"
#include "llglheaders.h"
#include "llhudrender.h"
#include "llresmgr.h"
#include "llviewerwindow.h"
#include "llavatarnamecache.h"
#include "llxmltree.h"
#include "llviewercontrol.h"

// [RLVa:KC] - Firestrom specific
#include "rlvhandler.h"
// [/RLVa:KC]

//bool LLHUDEffectLookAt::sDebugLookAt = false;

// packet layout
const S32 SOURCE_AVATAR = 0;
const S32 TARGET_OBJECT = 16;
const S32 TARGET_POS = 32;
const S32 LOOKAT_TYPE = 56;
const S32 PKT_SIZE = 57;

// throttle
const F32 MAX_SENDS_PER_SEC = 4.f;

const F32 MIN_DELTAPOS_FOR_UPDATE_SQUARED = 0.05f * 0.05f;
const F32 MIN_TARGET_OFFSET_SQUARED = 0.0001f;


// can't use actual F32_MAX, because we add this to the current frametime
const F32 MAX_TIMEOUT = F32_MAX / 2.f;

/**
 * Simple data class holding values for a particular type of attention.
 */
class LLAttention
{
public:
    LLAttention()
        : mTimeout(0.f),
          mPriority(0.f)
    {}
    LLAttention(F32 timeout, F32 priority, const std::string& name, LLColor3 color) :
      mTimeout(timeout), mPriority(priority), mName(name), mColor(color)
    {
    }
    F32 mTimeout, mPriority;
    std::string mName;
    LLColor3 mColor;
};

/**
 * Simple data class holding a list of attentions, one for every type.
 */
class LLAttentionSet
{
public:
    LLAttentionSet(const LLAttention attentions[])
    {
        for(int i=0; i<LOOKAT_NUM_TARGETS; i++)
        {
            mAttentions[i] = attentions[i];
        }
    }
    LLAttention mAttentions[LOOKAT_NUM_TARGETS];
    LLAttention& operator[](int idx) { return mAttentions[idx]; }
};

// Default attribute set data.
// Used to initialize the global attribute set objects, one of which will be
// refered to by the hud object at any given time.
// Note that the values below are only the default values and that any or all of them
// can be overwritten with customizing data from the XML file. The actual values below
// are those that will give exactly the same look-at behavior as before the ability
// to customize was added. - MG
static const
    LLAttention
        BOY_ATTS[] = { // default set of masculine attentions
            LLAttention(MAX_TIMEOUT, 0, "None",          LLColor3(0.3f, 0.3f, 0.3f)), // LOOKAT_TARGET_NONE
            LLAttention(3.f,         1, "Idle",          LLColor3(0.5f, 0.5f, 0.5f)), // LOOKAT_TARGET_IDLE
            LLAttention(4.f,         3, "AutoListen",    LLColor3(0.5f, 0.5f, 0.5f)), // LOOKAT_TARGET_AUTO_LISTEN
            LLAttention(2.f,         2, "FreeLook",      LLColor3(0.5f, 0.5f, 0.9f)), // LOOKAT_TARGET_FREELOOK
            LLAttention(4.f,         3, "Respond",       LLColor3(0.0f, 0.0f, 0.0f)), // LOOKAT_TARGET_RESPOND
            LLAttention(1.f,         4, "Hover",         LLColor3(0.5f, 0.9f, 0.5f)), // LOOKAT_TARGET_HOVER
            LLAttention(MAX_TIMEOUT, 0, "Conversation",  LLColor3(0.1f, 0.1f, 0.5f)), // LOOKAT_TARGET_CONVERSATION
            LLAttention(MAX_TIMEOUT, 6, "Select",        LLColor3(0.9f, 0.5f, 0.5f)), // LOOKAT_TARGET_SELECT
            LLAttention(MAX_TIMEOUT, 6, "Focus",         LLColor3(0.9f, 0.5f, 0.9f)), // LOOKAT_TARGET_FOCUS
            LLAttention(MAX_TIMEOUT, 7, "Mouselook",     LLColor3(0.9f, 0.9f, 0.5f)), // LOOKAT_TARGET_MOUSELOOK
            LLAttention(0.f,         8, "Clear",         LLColor3(1.0f, 1.0f, 1.0f)), // LOOKAT_TARGET_CLEAR
        },
        GIRL_ATTS[] = { // default set of feminine attentions
            LLAttention(MAX_TIMEOUT, 0, "None",          LLColor3(0.3f, 0.3f, 0.3f)), // LOOKAT_TARGET_NONE
            LLAttention(3.f,         1, "Idle",          LLColor3(0.5f, 0.5f, 0.5f)), // LOOKAT_TARGET_IDLE
            LLAttention(4.f,         3, "AutoListen",    LLColor3(0.5f, 0.5f, 0.5f)), // LOOKAT_TARGET_AUTO_LISTEN
            LLAttention(2.f,         2, "FreeLook",      LLColor3(0.5f, 0.5f, 0.9f)), // LOOKAT_TARGET_FREELOOK
            LLAttention(4.f,         3, "Respond",       LLColor3(0.0f, 0.0f, 0.0f)), // LOOKAT_TARGET_RESPOND
            LLAttention(1.f,         4, "Hover",         LLColor3(0.5f, 0.9f, 0.5f)), // LOOKAT_TARGET_HOVER
            LLAttention(MAX_TIMEOUT, 0, "Conversation",  LLColor3(0.1f, 0.1f, 0.5f)), // LOOKAT_TARGET_CONVERSATION
            LLAttention(MAX_TIMEOUT, 6, "Select",        LLColor3(0.9f, 0.5f, 0.5f)), // LOOKAT_TARGET_SELECT
            LLAttention(MAX_TIMEOUT, 6, "Focus",         LLColor3(0.9f, 0.5f, 0.9f)), // LOOKAT_TARGET_FOCUS
            LLAttention(MAX_TIMEOUT, 7, "Mouselook",     LLColor3(0.9f, 0.9f, 0.5f)), // LOOKAT_TARGET_MOUSELOOK
            LLAttention(0.f,         8, "Clear",         LLColor3(1.0f, 1.0f, 1.0f)), // LOOKAT_TARGET_CLEAR
        };

static LLAttentionSet
    gBoyAttentions(BOY_ATTS),
    gGirlAttentions(GIRL_ATTS);


static bool loadGender(LLXmlTreeNode* gender)
{
    if( !gender)
    {
        return false;
    }
    std::string str;
    gender->getAttributeString("name", str);
    LLAttentionSet& attentions = (str.compare("Masculine") == 0) ? gBoyAttentions : gGirlAttentions;
    for (LLXmlTreeNode* attention_node = gender->getChildByName( "param" );
         attention_node;
         attention_node = gender->getNextNamedChild())
    {
        attention_node->getAttributeString("attention", str);
        LLAttention* attention;
        if     (str == "idle")         attention = &attentions[LOOKAT_TARGET_IDLE];
        else if(str == "auto_listen")  attention = &attentions[LOOKAT_TARGET_AUTO_LISTEN];
        else if(str == "freelook")     attention = &attentions[LOOKAT_TARGET_FREELOOK];
        else if(str == "respond")      attention = &attentions[LOOKAT_TARGET_RESPOND];
        else if(str == "hover")        attention = &attentions[LOOKAT_TARGET_HOVER];
        else if(str == "conversation") attention = &attentions[LOOKAT_TARGET_CONVERSATION];
        else if(str == "select")       attention = &attentions[LOOKAT_TARGET_SELECT];
        else if(str == "focus")        attention = &attentions[LOOKAT_TARGET_FOCUS];
        else if(str == "mouselook")    attention = &attentions[LOOKAT_TARGET_MOUSELOOK];
        else return false;

        F32 priority, timeout;
        attention_node->getAttributeF32("priority", priority);
        attention_node->getAttributeF32("timeout", timeout);
        if(timeout < 0) timeout = MAX_TIMEOUT;
        attention->mPriority = priority;
        attention->mTimeout = timeout;
    }
    return true;
}

static bool loadAttentions()
{
    static bool first_time = true;
    if( ! first_time)
    {
        return true; // maybe not ideal but otherwise it can continue to fail forever.
    }
    first_time = false;

    std::string filename;
    filename = gDirUtilp->getExpandedFilename(LL_PATH_CHARACTER,"attentions.xml");
    LLXmlTree xml_tree;
    bool success = xml_tree.parseFile( filename, false );
    if( !success )
    {
        return false;
    }
    LLXmlTreeNode* root = xml_tree.getRoot();
    if( !root )
    {
        return false;
    }

    //-------------------------------------------------------------------------
    // <linden_attentions version="1.0"> (root)
    //-------------------------------------------------------------------------
    if( !root->hasName( "linden_attentions" ) )
    {
        LL_WARNS() << "Invalid linden_attentions file header: " << filename << LL_ENDL;
        return false;
    }

    std::string version;
    static LLStdStringHandle version_string = LLXmlTree::addAttributeString("version");
    if( !root->getFastAttributeString( version_string, version ) || (version != "1.0") )
    {
        LL_WARNS() << "Invalid linden_attentions file version: " << version << LL_ENDL;
        return false;
    }

    //-------------------------------------------------------------------------
    // <gender>
    //-------------------------------------------------------------------------
    for (LLXmlTreeNode* child = root->getChildByName( "gender" );
         child;
         child = root->getNextNamedChild())
    {
        if( !loadGender( child ) )
        {
            return false;
        }
    }

    return true;
}




//-----------------------------------------------------------------------------
// LLHUDEffectLookAt()
//-----------------------------------------------------------------------------
LLHUDEffectLookAt::LLHUDEffectLookAt(const U8 type) :
    LLHUDEffect(type),
    mKillTime(0.f),
    mLastSendTime(0.f),
    mMulticoloredLookAtTargetIndex(ELookAtType::LOOKAT_TARGET_AUTO_LISTEN), // Modificado.
    //<FS:AO improve use of controls with radiogroups>
    //mDebugLookAt( LLCachedControl<bool>(gSavedPerAccountSettings, "DebugLookAt", false))
    mDebugLookAt( LLCachedControl<S32>(gSavedPerAccountSettings, "DebugLookAt", 0))
    //</FS:AO>
{
    clearLookAtTarget();
    // parse the default sets
    loadAttentions();
    // initialize current attention set. switches when avatar sex changes.
    mAttentions = &gGirlAttentions;
}

//-----------------------------------------------------------------------------
// ~LLHUDEffectLookAt()
//-----------------------------------------------------------------------------
LLHUDEffectLookAt::~LLHUDEffectLookAt()
{
}

//-----------------------------------------------------------------------------
// packData()
//-----------------------------------------------------------------------------
#include "llviewermenu.h" // Modificado.
void LLHUDEffectLookAt::packData(LLMessageSystem *mesgsys)
{
    // pack both target object and position
    // position interpreted as offset if target object is non-null
    ELookAtType target_type = mTargetType;
    LLVector3d target_offset_global = mTargetOffsetGlobal;
    LLViewerObject* target_object = (LLViewerObject*)mTargetObject;
    LLViewerObject* source_object = (LLViewerObject*)mSourceObject;
    LLVOAvatar* source_avatar = NULL;

    if (!source_object) //kokua TODO: find out why this happens at all and fix there
    {
        LL_DEBUGS("HUDEffect") << "NULL-Object HUDEffectLookAt message" << LL_ENDL;
        markDead();
        return;
    }

    if (source_object->isAvatar())
    {
        source_avatar = (LLVOAvatar*)source_object;
    }
    else //AW: TODO: find out why this happens at all and fix there
    {
        LL_DEBUGS("HUDEffect") << "Non-Avatar HUDEffectLookAt message for ID: " << source_object->getID().asString() << LL_ENDL;
        markDead();
        return;
    }

    bool is_self = source_avatar && source_avatar->isSelf();
    static LLCachedControl<bool> is_private(gSavedSettings, "PrivateLookAtTarget", false);
    static LLCachedControl<bool> isLocalPrivate(gSavedSettings, "PrivateLocalLookAtTarget", false);
    // Modificado. (LookAt privado) Sem alvo (NONE) sempre e enviado: nao revela nada, e e o que apaga o ponto anterior
    // da tela dos outros. Com alvo, tudo e escondido, inclusive olhar para quem fala no chat (AUTO_LISTEN), que passava.
    const bool has_target = target_type != LOOKAT_TARGET_NONE;
    // Fim da modificação.
    if (!is_self) //AW: TODO: find out why this happens at all and fix there
    {
        LL_DEBUGS("HUDEffect") << "Non-self Avatar HUDEffectLookAt message for ID: " << source_avatar->getID().asString() << LL_ENDL;
        markDead();
        return;
    }
    else if (isLocalPrivate && is_private && has_target) // Modificado. (has_target) // AO: send nothing if we're not showing anything ourselves
    {
        markDead();
        return;
    }
    else if (is_private && has_target) // Modificado. (era target_type != LOOKAT_TARGET_AUTO_LISTEN) // AW: spoof boring lookat target to others if we still want real local effects.
    {
        //this mimicks "do nothing"
        target_type = LOOKAT_TARGET_AUTO_LISTEN;
        target_offset_global.setVec(2.5, 0.0, 0.0);
        target_object = mSourceObject;
    }
    // Pack the default data
    LLHUDEffect::packData(mesgsys);

    // Pack the type-specific data.  Uses a fun packed binary format.  Whee!
    U8 packed_data[PKT_SIZE];
    memset(packed_data, 0, PKT_SIZE);

    if (mSourceObject)
    {
        htolememcpy(&(packed_data[SOURCE_AVATAR]), mSourceObject->mID.mData, MVT_LLUUID, 16);
    }
    else
    {
        htolememcpy(&(packed_data[SOURCE_AVATAR]), LLUUID::null.mData, MVT_LLUUID, 16);
    }

    // pack both target object and position
    // position interpreted as offset if target object is non-null
    if (target_object) // Modificado. (era mTargetObject: com zoom no chao, o ponto falso ia para o canto do mapa)
    {
        htolememcpy(&(packed_data[TARGET_OBJECT]), target_object->mID.mData, MVT_LLUUID, 16);
    }
    else
    {
        htolememcpy(&(packed_data[TARGET_OBJECT]), LLUUID::null.mData, MVT_LLUUID, 16);
    }

    htolememcpy(&(packed_data[TARGET_POS]), target_offset_global.mdV, MVT_LLVector3d, 24);

    // Modificado. (NONE nao ganha cor: e ele que apaga o ponto)
    if (gSavedPerAccountSettings.getBOOL("MulticoloredLookAtTarget") && target_type != LOOKAT_TARGET_NONE)
    {
        ++mMulticoloredLookAtTargetIndex;
        if (mMulticoloredLookAtTargetIndex == ELookAtType::LOOKAT_NUM_TARGETS)
        {
            mMulticoloredLookAtTargetIndex = ELookAtType::LOOKAT_TARGET_FREELOOK;
        }

        // Note that when AutoLookAtTarget is active, the freelook and mouselook targets
        // destabilize the linear event (only noticed by other users), so skip them up.
        if (AutoLookAtTarget::sIsActive)
        {
            if (mMulticoloredLookAtTargetIndex == ELookAtType::LOOKAT_TARGET_FREELOOK ||
                mMulticoloredLookAtTargetIndex == ELookAtType::LOOKAT_TARGET_MOUSELOOK)
            {
                ++mMulticoloredLookAtTargetIndex;
            }
        }
        target_type = (ELookAtType)mMulticoloredLookAtTargetIndex;
    }
    // Fim da modificação.

    U8 lookAtTypePacked = (U8)target_type;

    htolememcpy(&(packed_data[LOOKAT_TYPE]), &lookAtTypePacked, MVT_U8, 1);

    mesgsys->addBinaryDataFast(_PREHASH_TypeData, packed_data, PKT_SIZE);

    mLastSendTime = mTimer.getElapsedTimeF32();
}

//-----------------------------------------------------------------------------
// unpackData()
//-----------------------------------------------------------------------------
void LLHUDEffectLookAt::unpackData(LLMessageSystem *mesgsys, S32 blocknum)
{
    LLVector3d new_target;
    U8 packed_data[PKT_SIZE];

    LLUUID dataId;
    mesgsys->getUUIDFast(_PREHASH_Effect, _PREHASH_ID, dataId, blocknum);

    if (!gAgentCamera.mLookAt.isNull() && dataId == gAgentCamera.mLookAt->getID())
    {
        return;
    }

    LLHUDEffect::unpackData(mesgsys, blocknum);
    LLUUID source_id;
    LLUUID target_id;
    S32 size = mesgsys->getSizeFast(_PREHASH_Effect, blocknum, _PREHASH_TypeData);
    if (size != PKT_SIZE)
    {
        LL_WARNS() << "LookAt effect with bad size " << size << LL_ENDL;
        return;
    }
    mesgsys->getBinaryDataFast(_PREHASH_Effect, _PREHASH_TypeData, packed_data, PKT_SIZE, blocknum);

    htolememcpy(source_id.mData, &(packed_data[SOURCE_AVATAR]), MVT_LLUUID, 16);

    LLViewerObject *objp = gObjectList.findObject(source_id);
    if (objp && objp->isAvatar())
    {
        setSourceObject(objp);
    }
    else
    {
        //LL_WARNS() << "Could not find source avatar for lookat effect" << LL_ENDL;
        return;
    }

    htolememcpy(target_id.mData, &(packed_data[TARGET_OBJECT]), MVT_LLUUID, 16);

    objp = gObjectList.findObject(target_id);

    htolememcpy(new_target.mdV, &(packed_data[TARGET_POS]), MVT_LLVector3d, 24);

    if (objp)
    {
        setTargetObjectAndOffset(objp, new_target);
    }
    else if (target_id.isNull())
    {
        setTargetPosGlobal(new_target);
    }
    else
    {
        //LL_WARNS() << "Could not find target object for lookat effect" << LL_ENDL;
    }

    U8 lookAtTypeUnpacked = 0;
    htolememcpy(&lookAtTypeUnpacked, &(packed_data[LOOKAT_TYPE]), MVT_U8, 1);
    if ((U8)LOOKAT_NUM_TARGETS > lookAtTypeUnpacked)
    {
        mTargetType = (ELookAtType)lookAtTypeUnpacked;
    }
    else
    {
        mTargetType = LOOKAT_TARGET_NONE;
        LL_DEBUGS("HUDEffect") << "Invalid target type: " << lookAtTypeUnpacked << LL_ENDL;
    }
    if (mTargetType == LOOKAT_TARGET_NONE)
    {
        clearLookAtTarget();
    }
}

//-----------------------------------------------------------------------------
// setTargetObjectAndOffset()
//-----------------------------------------------------------------------------
void LLHUDEffectLookAt::setTargetObjectAndOffset(LLViewerObject *objp, LLVector3d offset)
{
    mTargetObject = objp;
    mTargetOffsetGlobal = offset;
}

//-----------------------------------------------------------------------------
// setTargetPosGlobal()
//-----------------------------------------------------------------------------
void LLHUDEffectLookAt::setTargetPosGlobal(const LLVector3d &target_pos_global)
{
    mTargetObject = NULL;
    mTargetOffsetGlobal = target_pos_global;
}

//-----------------------------------------------------------------------------
// setLookAt()
// called by agent logic to set look at behavior locally, and propagate to sim
//-----------------------------------------------------------------------------
bool LLHUDEffectLookAt::setLookAt(ELookAtType target_type, LLViewerObject *object, LLVector3 position)
{
    if (!mSourceObject)
    {
        return false;
    }

    // <FS:Ansariel> Prefer custom FS lookat privacy code
    //static LLCachedControl<bool> enable_lookat_hints(gSavedSettings, "EnableLookAtTarget", true);
    //if (!enable_lookat_hints)
    //{
    //    // Clear the effect so it doesn't linger around if it gets disabled
    //    if (mTargetType != LOOKAT_TARGET_IDLE)
    //    {
    //        mTargetObject = gAgentAvatarp;
    //        mTargetType = LOOKAT_TARGET_IDLE;
    //        mTargetOffsetGlobal.set(2.f, 0.f, 0.f);
    //        setDuration(3.f);
    //        setNeedsSendToSim(true);
    //    }
    //    return false;
    //}
    // </FS:Ansariel>

    if (target_type >= LOOKAT_NUM_TARGETS)
    {
        LL_WARNS() << "Bad target_type " << (int)target_type << " - ignoring." << LL_ENDL;
        return false;
    }

    // must be same or higher priority than existing effect
    if ((*mAttentions)[target_type].mPriority < (*mAttentions)[mTargetType].mPriority)
    {
        return false;
    }

    // <FS:Ansariel> Prefer custom FS lookat privacy code
    //static LLCachedControl<bool> limit_lookat_hints(gSavedSettings, "LimitLookAtTarget", true);
    //// Don't affect the look at if object is gAgentAvatarp (cursor head follow)
    //if (limit_lookat_hints && object != gAgentAvatarp)
    //{
    //    // If it is a object
    //    if (object)
    //    {
    //        position += object->getRenderPosition();
    //        object = NULL;
    //    }

    //    LLVector3 agentHeadPosition = gAgentAvatarp->mHeadp->getWorldPosition();
    //    float dist = (float)dist_vec(agentHeadPosition, position);

    //    static LLCachedControl<F32> limit_lookat_hints_distance(gSavedSettings, "LimitLookAtTargetDistance", 2.0f);
    //    if (dist > limit_lookat_hints_distance)
    //    {
    //        LLVector3 headOffset = position - agentHeadPosition;
    //        headOffset *= limit_lookat_hints_distance / dist;
    //        position.setVec(agentHeadPosition + headOffset);
    //    }
    //}
    // </FS:Ansariel>

    F32 current_time  = mTimer.getElapsedTimeF32();

    //<FS:LO> FIRE-23524 Option to limit look at target to a sphere around the avatar's head.
    //// type of lookat behavior or target object has changed
    //bool lookAtChanged = (target_type != mTargetType) || (object != mTargetObject);

    //// lookat position has moved a certain amount and we haven't just sent an update
    //lookAtChanged = lookAtChanged || ((dist_vec_squared(position, mLastSentOffsetGlobal) > MIN_DELTAPOS_FOR_UPDATE_SQUARED) &&
    //  ((current_time - mLastSendTime) > (1.f / MAX_SENDS_PER_SEC)));

    //if (lookAtChanged)
    //{
    //  mLastSentOffsetGlobal = position;
    //  F32 timeout = (*mAttentions)[target_type].mTimeout;
    //  setDuration(timeout);
    //  setNeedsSendToSim(true);
    //}
 //
    //if (target_type == LOOKAT_TARGET_CLEAR)
    //{
    //  clearLookAtTarget();
    //}
    //else
    //{
    //  mTargetType = target_type;
    //  mTargetObject = object;
    //  if (object)
    //  {
    //      mTargetOffsetGlobal.setVec(position);
    //  }
    //  else
    //  {
    //      mTargetOffsetGlobal = gAgent.getPosGlobalFromAgent(position);
    //  }
    //}


    static LLCachedControl<bool> s_EnableLimiter(gSavedSettings, "FSLookAtTargetLimitDistance");
    bool lookAtShouldClamp = s_EnableLimiter &&
                        (*mAttentions)[mTargetType].mName != "None" &&
                        (*mAttentions)[mTargetType].mName != "Idle" &&
                        (*mAttentions)[mTargetType].mName != "Respond" &&
                        (*mAttentions)[mTargetType].mName != "Conversation" &&
                        (*mAttentions)[mTargetType].mName != "FreeLook" &&
                        (*mAttentions)[mTargetType].mName != "AutoListen";

    if (!lookAtShouldClamp) //We do a similar but seperate calculation if we are doing limited distances
    {
        // type of lookat behavior or target object has changed
        bool lookAtChanged = (target_type != mTargetType) || (object != mTargetObject);

        // lookat position has moved a certain amount and we haven't just sent an update
        lookAtChanged = lookAtChanged || ((dist_vec_squared(position, mLastSentOffsetGlobal) > MIN_DELTAPOS_FOR_UPDATE_SQUARED) &&
            ((current_time - mLastSendTime) > (1.f / MAX_SENDS_PER_SEC)));

        if (lookAtChanged)
        {
            mLastSentOffsetGlobal = position;
            F32 timeout = (*mAttentions)[target_type].mTimeout;
            setDuration(timeout);
            setNeedsSendToSim(true);
        }
    }

    if (target_type == LOOKAT_TARGET_CLEAR)
    {
        clearLookAtTarget();
    }
    else
    {
        mTargetType = target_type;
        mTargetObject = object;
        if (object)
        {
            if (lookAtShouldClamp)
            {
                if (object->isAvatar())
                {
                    if (auto avatar = static_cast<LLVOAvatar*>(object); !avatar->isSelf())
                    {
                        // Looking at another avatar, have to aim at its head here since calcTargetPosition() doesn't do it anymore because we clear mTargetObject
                        mTargetOffsetGlobal.setVec(gAgent.getPosGlobalFromAgent(avatar->mHeadp->getWorldPosition()));
                        mTargetObject = nullptr;
                    }
                    else
                    {
                        // Continue normal when looking at ourself - lookat will be within the limit anyway
                        mTargetOffsetGlobal.setVec(position);
                    }
                }
                else
                {
                    mTargetOffsetGlobal.setVec(object->getPositionGlobal() + (LLVector3d)(position * object->getRotationRegion()));
                    mTargetObject = nullptr;
                }
            }
            else
            {
                mTargetOffsetGlobal.setVec(position);
            }
        }
        else
        {
            mTargetOffsetGlobal = gAgent.getPosGlobalFromAgent(position);
        }

        if (lookAtShouldClamp && !mTargetObject)
        {
            static LLCachedControl<F32> s_Radius(gSavedSettings, "FSLookAtTargetMaxDistance");

            LLVector3d headPosition = gAgent.getPosGlobalFromAgent(gAgentAvatarp->mHeadp->getWorldPosition());
            float distance = (float)dist_vec(mTargetOffsetGlobal, headPosition);

            if (distance > s_Radius)
            {
                LLVector3d vecDistFromObjectToHead = mTargetOffsetGlobal - headPosition;
                vecDistFromObjectToHead *= s_Radius / distance;
                mTargetOffsetGlobal.setVec(headPosition + vecDistFromObjectToHead);
            }

            //Do the changed calculation except this time for limited distances
            // type of lookat behavior or target object has changed
            bool lookAtChanged = (target_type != mTargetType);

            // lookat position has moved a certain amount and we haven't just sent an update
            lookAtChanged = lookAtChanged ||
                ((dist_vec_squared(gAgent.getPosAgentFromGlobal(mTargetOffsetGlobal), mLastSentOffsetGlobal) > MIN_DELTAPOS_FOR_UPDATE_SQUARED) &&
                    ((current_time - mLastSendTime) > (1.f / MAX_SENDS_PER_SEC)));

            if (lookAtChanged)
            {
                mLastSentOffsetGlobal = gAgent.getPosAgentFromGlobal(mTargetOffsetGlobal);
                F32 timeout = (*mAttentions)[target_type].mTimeout;
                setDuration(timeout);
                setNeedsSendToSim(true);
            }
        }
        //</FS:LO> FIRE-23524 Option to limit look at target to a sphere around the avatar's head.

        mKillTime = mTimer.getElapsedTimeF32() + mDuration;

        update();
    }
    return true;
}

//-----------------------------------------------------------------------------
// clearLookAtTarget()
//-----------------------------------------------------------------------------
void LLHUDEffectLookAt::clearLookAtTarget()
{
    mTargetObject = NULL;
    mTargetOffsetGlobal.clearVec();
    mTargetType = LOOKAT_TARGET_NONE;
    if (mSourceObject.notNull())
    {
        ((LLVOAvatar*)(LLViewerObject*)mSourceObject)->stopMotion(ANIM_AGENT_HEAD_ROT);
    }
}

//-----------------------------------------------------------------------------
// markDead()
//-----------------------------------------------------------------------------
void LLHUDEffectLookAt::markDead()
{
    if (mSourceObject.notNull())
    {
        ((LLVOAvatar*)(LLViewerObject*)mSourceObject)->removeAnimationData("LookAtPoint");
    }

    mSourceObject = NULL;
    clearLookAtTarget();
    LLHUDEffect::markDead();
}

void LLHUDEffectLookAt::setSourceObject(LLViewerObject* objectp)
{
    // restrict source objects to avatars
    if (objectp && objectp->isAvatar())
    {
        LLHUDEffect::setSourceObject(objectp);
    }
}

//-----------------------------------------------------------------------------
// render()
//-----------------------------------------------------------------------------
// Modificado. (Fun LookAt)
#include "llframetimer.h"
// Modificado. (Fun LookAt - versao que os OUTROS veem)
// Cria N efeitos de look-at proprios (fonte = seu avatar) em volta da cabeca e os reenvia a ~4x/s.
// Como o look-at e transmitido ao sim, quem tiver "Show Look At" ligado ve esses pontos em volta de
// voce. Numero fixo e baixo (nao e spam). Ligado/desligado pela mesma setting "FunLookAt".
#include "lleventtimer.h"
#include "llhudmanager.h"
#include "llhudobject.h"

class FSLookAtStar final : public LLEventTimer
{
public:
    static FSLookAtStar& instance()
    {
        // Modificado. (blindagem: static local -> ponteiro no heap. LLEventTimer::updateClass()
        // faz "delete" no timer se tick() retornar true; hoje tick() sempre retorna false, mas se
        // isso mudar, um delete sobre o static local corromperia o heap -- igual ao bug do
        // LocalAnimationKeeper. Alocar uma vez no heap elimina esse risco. E um unico objeto, vivo
        // ate o fim do processo (leaky singleton), nao um vazamento crescente.)
        static FSLookAtStar* sInstance = new FSLookAtStar();
        return *sInstance;
    }

    bool tick() override
    {
        // Modificado. (LookAt privado) Com as duas opcoes marcadas nada e enviado: apaga os pontos, senao os ultimos
        // ficariam presos na tela dos outros.
        const bool hidden = gSavedSettings.getBOOL("PrivateLookAtTarget") && gSavedSettings.getBOOL("PrivateLocalLookAtTarget");
        if (!gSavedPerAccountSettings.getBOOL("FunLookAt") || hidden || gAgentAvatarp.isNull())
        {
            // Modificado. Desligando: primeiro manda LOOKAT_TARGET_CLEAR (duracao 0: some na hora
            // nos outros e para a rotacao da cabeca); so no tick seguinte mata os efeitos, dando
            // tempo do envio ao sim.
            if (!mRays.empty())
            {
                if (!mClearing && gAgentAvatarp.notNull())
                {
                    for (S32 i = 0; i < (S32)mRays.size(); ++i)
                    {
                        if (mRays[i].notNull() && !mRays[i]->isDead())
                        {
                            mRays[i]->setLookAt(LOOKAT_TARGET_CLEAR, gAgentAvatarp, LLVector3(2.f, 0.f, 0.f));
                            mRays[i]->setNeedsSendToSim(true); // Modificado. forca o envio do CLEAR ao sim (o limitador de distancia pode fazer o setLookAt pular o envio, deixando o ponto preso nos outros)
                        }
                    }
                    mClearing = true;
                }
                else
                {
                    killRays();
                }
            }
            return false; // mantem o timer vivo, ocioso
        }

        mClearing = false;

        if (mRays.empty())
        {
            for (S32 i = 0; i < NUM_RAYS; ++i)
            {
                LLHUDEffectLookAt* e =
                    (LLHUDEffectLookAt*)LLHUDManager::getInstance()->createViewerEffect(LLHUDObject::LL_HUD_EFFECT_LOOKAT);
                if (e)
                {
                    e->setSourceObject(gAgentAvatarp);
                    mRays.push_back(e);
                }
            }
        }

        F32 spin = (F32)LLFrameTimer::getElapsedSeconds() * 0.5f;
        for (S32 i = 0; i < (S32)mRays.size(); ++i)
        {
            if (mRays[i].isNull() || mRays[i]->isDead())
            {
                killRays(); // algum morreu: recria no proximo tick
                return false;
            }
            F32       ang = spin + (6.2831853f * i / NUM_RAYS);
            LLVector3 offset(cosf(ang) * RADIUS, sinf(ang) * RADIUS, 0.f);
            // Modificado. A cor do crosshair nos OUTROS vem do TIPO. Paleta colorida (azul, verde,
            // vermelho, magenta, azul-escuro). Atencao: Select/Focus tem prioridade alta e podem
            // girar a cabeca; se incomodar, deixar so LOOKAT_TARGET_CONVERSATION (prioridade 0).
            static const ELookAtType palette[] = { LOOKAT_TARGET_FREELOOK, LOOKAT_TARGET_HOVER,
                                                   LOOKAT_TARGET_SELECT, LOOKAT_TARGET_FOCUS,
                                                   LOOKAT_TARGET_CONVERSATION };
            mRays[i]->setLookAt(palette[i % 5], gAgentAvatarp, offset);
        }
        return false;
    }

private:
    FSLookAtStar() : LLEventTimer(0.25f) {} // ~4x por segundo

    void killRays()
    {
        for (S32 i = 0; i < (S32)mRays.size(); ++i)
        {
            if (mRays[i].notNull() && !mRays[i]->isDead())
            {
                mRays[i]->markDead();
            }
        }
        mRays.clear();
        mClearing = false;
    }

    std::vector<LLPointer<LLHUDEffectLookAt> > mRays;
    bool                                       mClearing{ false };
    static const S32 NUM_RAYS = 12;
    static const F32 RADIUS;
};
const F32 FSLookAtStar::RADIUS = 1.5f;

// Modificado. Inicia o timer do Fun LookAt (chamado uma vez no login).
void fsStartLookAtStar()
{
    FSLookAtStar::instance();
}

// Modificado. (Fun Rainbow e Fun Text) ---------------------------------------------------------
// Desenhos no ar que os OUTROS tambem veem, feitos de manchas de particulas: efeitos SPHERE
// (LLHUDEffectSpiral) sem objeto-fonte, cada um com posicao e cor proprias (as duas viajam no pacote
// ViewerEffect). No viewer de quem recebe:
// - o tamanho da mancha e fixo: as particulas giram num raio de 1 m e sobem 1 m;
// - uma mancha ja criada nao muda de lugar: para mover, cria outra e a antiga expira sozinha;
// - as particulas somem a mais de 50 m da camera, e cabem umas 4000 na tela (cada mancha usa ~30).
#include "llhudeffecttrail.h" // LLHUDEffectSpiral
#include "llnotificationsutil.h"
#include "llworld.h"

class FSParticleDrawing : public LLEventTimer
{
protected:
    FSParticleDrawing(F32 period) : LLEventTimer(period) {}

    void addPoint(const LLVector3d& pos, const LLColor4U& color, F32 life)
    {
        // Os tipos SPHERE sao sempre criados como LLHUDEffectSpiral (ver LLHUDObject::addHUDEffect).
        LLHUDEffectSpiral* effect = static_cast<LLHUDEffectSpiral*>(
            LLHUDManager::getInstance()->createViewerEffect(LLHUDObject::LL_HUD_EFFECT_SPHERE));
        if (!effect)
        {
            return;
        }
        effect->setPositionGlobal(pos);
        effect->setColor(color);
        send(effect, life);
        mPoints.push_back(effect);
    }

    static void send(LLHUDEffectSpiral* effect, F32 life)
    {
        effect->setDuration(life);
        effect->setNeedsSendToSim(true);
        effect->triggerLocal(); // desenha/renova na sua tela
    }

    // Primeiro manda duracao 0 (apaga tambem na tela dos outros); no tick seguinte descarta.
    void turnOff()
    {
        if (mPoints.empty())
        {
            return;
        }
        if (mTurningOff)
        {
            clearPoints();
            return;
        }
        for (LLPointer<LLHUDEffectSpiral>& point : mPoints)
        {
            if (!point->isDead())
            {
                point->setDuration(0.f);
                point->setNeedsSendToSim(true);
            }
        }
        mTurningOff = true;
    }

    void clearPoints()
    {
        for (LLPointer<LLHUDEffectSpiral>& point : mPoints)
        {
            if (!point->isDead())
            {
                point->markDead();
            }
        }
        mPoints.clear();
        mTurningOff = false;
    }

    std::vector<LLPointer<LLHUDEffectSpiral> > mPoints;
    bool mTurningOff{ false };
};

// Modificado. (Fun Rainbow) ----------------------------------------------------------------------
// Arco-iris a frente do avatar. As faixas ficam a mais de 1 m uma da outra; mais perto, as cores se
// misturam. Parado, so renova os pontos; ao andar ou virar, cria o arco de novo no lugar novo.

// Parametros ajustaveis. Arco maior = mais pontos = mais mensagens e particulas.
static const F32 FS_RAINBOW_INNER_WIDTH    = 3.6f;  // faixa de dentro: meia largura (m)
static const F32 FS_RAINBOW_INNER_HEIGHT   = 2.4f;  // faixa de dentro: altura (m)
static const F32 FS_RAINBOW_WIDTH_STEP     = 1.7f;  // distancia entre faixas nas laterais (m)
static const F32 FS_RAINBOW_HEIGHT_STEP    = 1.05f; // distancia entre faixas no topo (m)
static const F32 FS_RAINBOW_FORWARD        = 6.f;   // distancia a frente do avatar (m)
static const F32 FS_RAINBOW_MOVE_DIST      = 1.5f;  // andou isto: refaz o arco (m)
static const F32 FS_RAINBOW_MOVE_COS       = 0.9f;  // virou mais que ~25 graus: refaz o arco
static const F32 FS_RAINBOW_TICK           = 0.25f; // intervalo do timer (s)
static const S32 FS_RAINBOW_REFRESH_TICKS  = 6;     // cada ponto e renovado a cada 6 ticks (1,5 s)
static const F64 FS_RAINBOW_MIN_REBUILD    = 1.25;  // intervalo minimo entre dois arcos novos (s)
static const F32 FS_RAINBOW_LIFE_NEW       = 2.4f;  // vida de um ponto novo; curta = rastro curto (s)
static const F64 FS_RAINBOW_REFRESH_DELAY  = 0.6;   // so renova depois disto: andando, refaz antes (s)
static const F32 FS_RAINBOW_LIFE_KEEP      = 3.2f;  // vida de um ponto renovado (s)

class FSRainbow final : public FSParticleDrawing
{
public:
    static void create()
    {
        // Ponteiro no heap: LLEventTimer pode dar delete no timer, entao nao usar static local.
        static FSRainbow* sInstance = new FSRainbow();
        (void)sInstance;
    }

    bool tick() override
    {
        // Com o Fun Text ligado, espera: os dois juntos passam do limite de particulas.
        if (!gSavedPerAccountSettings.getBOOL("FunRainbow") || gSavedPerAccountSettings.getBOOL("FunText")
            || !isAgentAvatarValid())
        {
            turnOff();
            return false; // timer continua vivo, ocioso
        }
        mTurningOff = false;

        LLVector3 ahead = gAgent.getAtAxis();
        ahead.mV[VZ] = 0.f;
        if (ahead.normalize() < 0.01f)
        {
            ahead = mAhead;
        }
        const LLVector3d pos = gAgent.getPositionGlobal();
        const F64        now = LLFrameTimer::getElapsedSeconds();

        const bool moved = dist_vec(pos, mCenter) > FS_RAINBOW_MOVE_DIST || ahead * mAhead < FS_RAINBOW_MOVE_COS;
        if (mPoints.empty() || (moved && now - mBuiltAt >= FS_RAINBOW_MIN_REBUILD))
        {
            mCenter  = pos;
            mAhead   = ahead;
            mBuiltAt = now;
            build();
        }
        else if (!moved && now - mBuiltAt >= FS_RAINBOW_REFRESH_DELAY)
        {
            refresh();
        }
        return false;
    }

private:
    FSRainbow() : FSParticleDrawing(FS_RAINBOW_TICK) {}

    void build()
    {
        clearPoints();
        mPhase = 0;

        static const LLColor4U colors[] = { LLColor4U(150, 0, 255, 255), LLColor4U(0, 110, 255, 255),
                                            LLColor4U(0, 255, 0, 255),   LLColor4U(255, 255, 0, 255),
                                            LLColor4U(255, 128, 0, 255), LLColor4U(255, 0, 0, 255) };
        const S32 count = (S32)(sizeof(colors) / sizeof(colors[0]));
        for (S32 band = 0; band < count; ++band) // violeta por dentro, vermelho por fora
        {
            addBand(FS_RAINBOW_INNER_WIDTH + FS_RAINBOW_WIDTH_STEP * band,
                    FS_RAINBOW_INNER_HEIGHT + FS_RAINBOW_HEIGHT_STEP * band, colors[band]);
        }
    }

    // Uma faixa em meia elipse. O espaco entre os pontos acompanha o formato da mancha (~2 m de
    // largura por ~1 m de altura), para nao deixar vaos nas laterais nem amontoar no topo.
    void addBand(F32 half_width, F32 height, const LLColor4U& color)
    {
        const S32 STEPS = 128;
        F32 lengths[STEPS + 1];
        lengths[0] = 0.f;
        for (S32 i = 1; i <= STEPS; ++i)
        {
            const F32 a  = F_PI * (F32)(i - 1) / (F32)STEPS;
            const F32 b  = F_PI * (F32)i / (F32)STEPS;
            const F32 dx = (cosf(b) - cosf(a)) * half_width / 2.1f;
            const F32 dz = (sinf(b) - sinf(a)) * height / 1.15f;
            lengths[i] = lengths[i - 1] + sqrtf(dx * dx + dz * dz);
        }

        const S32 segments = llmax(1, (S32)ceilf(lengths[STEPS]));
        S32 step = 0;
        for (S32 i = 0; i <= segments; ++i)
        {
            const F32 wanted = lengths[STEPS] * (F32)i / (F32)segments;
            while (step < STEPS && lengths[step] < wanted)
            {
                ++step;
            }
            const F32 angle  = F_PI * (F32)step / (F32)STEPS;
            const F32 across = cosf(angle) * half_width;
            const F32 up     = sinf(angle) * height;
            LLVector3d point = mCenter;
            point.mdV[VX] += mAhead.mV[VX] * FS_RAINBOW_FORWARD - mAhead.mV[VY] * across;
            point.mdV[VY] += mAhead.mV[VY] * FS_RAINBOW_FORWARD + mAhead.mV[VX] * across;
            point.mdV[VZ] += up - 0.5; // a posicao do avatar e a pelve; a mancha desce mais 0,5 m
            addPoint(point, color, FS_RAINBOW_LIFE_NEW);
        }
    }

    // Renova 1/6 dos pontos por tick, para nao mandar todas as mensagens no mesmo quadro.
    void refresh()
    {
        for (S32 i = mPhase; i < (S32)mPoints.size(); i += FS_RAINBOW_REFRESH_TICKS)
        {
            if (mPoints[i]->isDead())
            {
                clearPoints(); // expirou (ex.: viewer congelado): refaz tudo no proximo tick
                return;
            }
            send(mPoints[i], FS_RAINBOW_LIFE_KEEP);
        }
        mPhase = (mPhase + 1) % FS_RAINBOW_REFRESH_TICKS;
    }

    LLVector3d mCenter;
    LLVector3  mAhead{ 1.f, 0.f, 0.f };
    F64        mBuiltAt{ 0.0 };
    S32        mPhase{ 0 };
};

// Modificado. Inicia o timer do Fun Rainbow (chamado uma vez em LLAgent::init()).
void fsStartRainbow()
{
    FSRainbow::create();
}
// Fim da modificação. (Fun Rainbow) -----------------------------------------------------------

// Modificado. (Fun Text) -------------------------------------------------------------------------
// Escreve uma frase no ar com letras de ~7 m, no estilo do Fun Rainbow. Frase comprida vira varias telas (ate
// duas linhas cada), uma depois da outra, e recomeca. O texto fica atras do avatar, virado para as pessoas por
// perto; sem ninguem, para a sua camera. A cada tela ele acompanha o lugar onde voce esta.
// O menu so liga "FunText"; a janelinha que pede a frase abre aqui (notificacao FSFunText, em notifications.xml).

// Parametros ajustaveis.
static const F32 FS_TEXT_COLUMN     = 2.1f;  // distancia entre as colunas de manchas (m)
static const F32 FS_TEXT_MIN_COLUMN = 1.7f;  // idem, numa palavra comprida
static const F32 FS_TEXT_ROW        = 1.3f;  // distancia entre as linhas de manchas (m)
static const F32 FS_TEXT_LEADING    = 1.8f;  // espaco entre as duas linhas de texto (m)
static const F32 FS_TEXT_WIDTH      = 44.f;  // largura desejada de uma linha de texto (m)
static const S32 FS_TEXT_MAX_WORD   = 34;    // palavra mais larga que isto e partida (colunas)
static const S32 FS_TEXT_POINTS     = 120;   // manchas por tela (~3600 particulas; o limite de fabrica e 4096)
static const F32 FS_TEXT_DISTANCE   = 30.f;  // distancia entre o texto e quem le: cabe na tela, e nao some (m)
static const F32 FS_TEXT_HEIGHT     = 2.5f;  // altura da base acima do avatar (m)
static const F32 FS_TEXT_READERS    = 60.f;  // so conta quem esta ate esta distancia (m)
static const F32 FS_TEXT_TICK       = 0.1f;  // intervalo do timer (s)
static const S32 FS_TEXT_PER_TICK   = 6;     // manchas enviadas por tick: escreve aos poucos, sem rajada
static const F64 FS_TEXT_SHOW       = 5.0;   // tempo de cada tela depois de escrita (s)
static const F64 FS_TEXT_SHOW_ONLY  = 12.0;  // idem, quando a frase cabe numa tela so (s)
static const F64 FS_TEXT_GAP        = 1.4;   // pausa entre telas: as particulas levam 1 s para sumir (s)

class FSFunText final : public FSParticleDrawing
{
public:
    static void create()
    {
        // Ponteiro no heap: LLEventTimer pode dar delete no timer, entao nao usar static local.
        static FSFunText* sInstance = new FSFunText();
        (void)sInstance;
    }

    bool tick() override
    {
        if (!gSavedPerAccountSettings.getBOOL("FunText"))
        {
            turnOff();
            mPages.clear();
            return false; // timer continua vivo, ocioso
        }
        if (!isAgentAvatarValid()) // no meio de um teleporte
        {
            return false;
        }
        if (mPages.empty())
        {
            askText();
            return false;
        }

        const F64 now = LLFrameTimer::getElapsedSeconds();
        if (now >= mPageEnd + FS_TEXT_GAP)
        {
            startPage(now);
        }
        write((F32)(mPageEnd - now));
        return false;
    }

private:
    struct Cell // uma mancha de uma letra
    {
        F32 mAcross; // para a direita de quem le (m)
        F32 mUp;
        S32 mLetter;
    };
    typedef std::vector<Cell> Page;

    FSFunText() : FSParticleDrawing(FS_TEXT_TICK) {}

    // ---- Texto ----

    void askText()
    {
        if (mAsking)
        {
            return;
        }
        mAsking = true;
        LLNotificationsUtil::add("FSFunText", LLSD().with("TEXT", gSavedPerAccountSettings.getString("FunTextMessage")), LLSD(),
            [this](const LLSD& notification, const LLSD& response)
            {
                mAsking = false;
                if (LLNotificationsUtil::getSelectedOption(notification, response) == 0)
                {
                    const std::string text = response["message"].asString();
                    gSavedPerAccountSettings.setString("FunTextMessage", text);
                    layOut(text);
                }
                if (mPages.empty()) // cancelou, ou nao ha nada para desenhar
                {
                    gSavedPerAccountSettings.setBOOL("FunText", false);
                }
            });
    }

    // Letras em 5 linhas (de cima para baixo); 1 = mancha. NULL se nao ha desenho para este caractere.
    static const char* glyph(char c)
    {
        static const std::map<char, const char*> font = {
            { 'A', "010" "101" "111" "101" "101" }, { 'B', "110" "101" "110" "101" "110" },
            { 'C', "111" "100" "100" "100" "111" }, { 'D', "110" "101" "101" "101" "110" },
            { 'E', "111" "100" "110" "100" "111" }, { 'F', "111" "100" "110" "100" "100" },
            { 'G', "1111" "1000" "1011" "1001" "1111" }, { 'H', "101" "101" "111" "101" "101" },
            { 'I', "1" "1" "1" "1" "1" },           { 'J', "001" "001" "001" "101" "111" },
            { 'K', "101" "101" "110" "101" "101" }, { 'L', "100" "100" "100" "100" "111" },
            { 'M', "10001" "11011" "10101" "10001" "10001" }, { 'N', "1001" "1101" "1011" "1001" "1001" },
            { 'O', "111" "101" "101" "101" "111" }, { 'P', "111" "101" "111" "100" "100" },
            { 'Q', "111" "101" "101" "111" "001" }, { 'R', "110" "101" "110" "101" "101" },
            { 'S', "111" "100" "111" "001" "111" }, { 'T', "111" "010" "010" "010" "010" },
            { 'U', "101" "101" "101" "101" "111" }, { 'V', "101" "101" "101" "101" "010" },
            { 'W', "10001" "10001" "10101" "11011" "10001" }, { 'X', "101" "101" "010" "101" "101" },
            { 'Y', "101" "101" "010" "010" "010" }, { 'Z', "111" "001" "010" "100" "111" },
            { '0', "111" "101" "101" "101" "111" }, { '1', "01" "11" "01" "01" "01" },
            { '2', "111" "001" "111" "100" "111" }, { '3', "111" "001" "111" "001" "111" },
            { '4', "101" "101" "111" "001" "001" }, { '5', "111" "100" "111" "001" "111" },
            { '6', "111" "100" "111" "101" "111" }, { '7', "111" "001" "001" "001" "001" },
            { '8', "111" "101" "111" "101" "111" }, { '9', "111" "101" "111" "001" "111" },
            { '!', "1" "1" "1" "0" "1" },           { '?', "111" "001" "011" "000" "010" },
            { '.', "0" "0" "0" "0" "1" },           { ',', "0" "0" "0" "1" "1" },
            { ':', "0" "1" "0" "1" "0" },           { '-', "00" "00" "11" "00" "00" },
            { '+', "000" "010" "111" "010" "000" }, { '/', "001" "001" "010" "100" "100" },
        };
        const std::map<char, const char*>::const_iterator it = font.find(c);
        return it != font.end() ? it->second : NULL;
    }

    // Maiusculas e sem acento ("Olá" -> "OLA"). O que nao tem desenho vira espaco.
    static std::string simplify(const std::string& text)
    {
        static const char* PLAIN = "AAAAAAACEEEEIIIIDNOOOOO OUUUUY"; // U+00C0 a U+00DD sem acento
        std::string result;
        for (llwchar c : utf8str_to_wstring(text))
        {
            if ((c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFD))
            {
                c -= 0x20; // minuscula -> maiuscula
            }
            if (c >= 0xC0 && c <= 0xDD)
            {
                c = PLAIN[c - 0xC0];
            }
            result += (c < 0x80 && glyph((char)c)) ? (char)c : ' ';
        }
        return result;
    }

    static S32 columns(const std::string& line) // largura, contando 1 coluna entre as letras
    {
        S32 width = -1;
        for (char c : line)
        {
            width += c == ' ' ? 2 : (S32)strlen(glyph(c)) / 5 + 1;
        }
        return width;
    }

    // Texto -> linhas -> telas
    void layOut(const std::string& text)
    {
        const S32 max_line = (S32)(FS_TEXT_WIDTH / FS_TEXT_COLUMN);
        std::vector<std::string> lines;
        for (std::string word : LLStringUtil::getTokens(simplify(text), " "))
        {
            while (columns(word) > FS_TEXT_MAX_WORD)
            {
                size_t size = word.size() - 1;
                while (columns(word.substr(0, size) + "-") > FS_TEXT_MAX_WORD)
                {
                    --size;
                }
                lines.push_back(word.substr(0, size) + "-");
                word = word.substr(size);
            }
            if (!lines.empty() && columns(lines.back() + " " + word) <= max_line)
            {
                lines.back() += " " + word;
            }
            else
            {
                lines.push_back(word);
            }
        }

        mPages.clear();
        S32  letter = 0;
        bool full   = true; // a ultima tela ja tem duas linhas
        for (const std::string& line : lines)
        {
            const Page cells = layOutLine(line, &letter);
            const bool fits  = !full && mPages.back().size() + cells.size() <= (size_t)FS_TEXT_POINTS;
            if (fits) // vai embaixo da linha anterior
            {
                for (Cell& cell : mPages.back())
                {
                    cell.mUp += FS_TEXT_ROW * 5.f + FS_TEXT_LEADING;
                }
                mPages.back().insert(mPages.back().end(), cells.begin(), cells.end());
            }
            else
            {
                mPages.push_back(cells);
            }
            full = fits;
        }

        // Poucas letras: repete as manchas no mesmo lugar, que ficam mais fortes.
        for (Page& page : mPages)
        {
            const Page   once   = page;
            const size_t copies = llclamp((size_t)FS_TEXT_POINTS / once.size(), (size_t)1, (size_t)3);
            for (size_t i = 1; i < copies; ++i)
            {
                page.insert(page.end(), once.begin(), once.end());
            }
        }
        mPage    = mPages.size(); // o proximo tick comeca pela primeira
        mPageEnd = -FS_TEXT_GAP;
    }

    static Page layOutLine(const std::string& line, S32* letter)
    {
        Page      cells;
        const S32 width  = columns(line);
        const F32 column = llclamp(FS_TEXT_WIDTH / (F32)width, FS_TEXT_MIN_COLUMN, FS_TEXT_COLUMN);
        S32       left   = 0;
        for (char c : line)
        {
            if (c == ' ')
            {
                left += 2;
                continue;
            }
            const char* pixels = glyph(c);
            const S32   size   = (S32)strlen(pixels) / 5;
            for (S32 i = 0; i < size * 5; ++i)
            {
                if (pixels[i] == '1')
                {
                    const Cell cell = { ((F32)(left + i % size) - (F32)(width - 1) * 0.5f) * column,
                                        (F32)(4 - i / size) * FS_TEXT_ROW, *letter };
                    cells.push_back(cell);
                }
            }
            left += size + 1;
            ++*letter;
        }
        return cells;
    }

    // ---- Desenho ----

    void startPage(F64 now)
    {
        clearPoints();
        const bool last = mPage + 1 >= mPages.size();
        mPage    = last ? 0 : mPage + 1;
        mWritten = 0;
        mPageEnd = now + (F64)mPages[mPage].size() / FS_TEXT_PER_TICK * FS_TEXT_TICK
                   + (mPages.size() == 1 ? FS_TEXT_SHOW_ONLY : FS_TEXT_SHOW);
        placeText();
    }

    // Escreve um pouco por tick. Depois passa de novo por tudo, para o caso de alguma mensagem ter se perdido.
    void write(F32 life)
    {
        const Page& page = mPages[mPage];
        for (S32 i = 0; i < FS_TEXT_PER_TICK && mWritten < page.size() * 2 && life > 0.5f; ++i, ++mWritten)
        {
            if (mWritten < page.size())
            {
                static const LLColor4U colors[] = { LLColor4U(255, 235, 30, 255), LLColor4U(255, 255, 255, 255),
                                                    LLColor4U(255, 90, 190, 255), LLColor4U(255, 150, 30, 255),
                                                    LLColor4U(140, 255, 50, 255), LLColor4U(255, 60, 50, 255) };
                const Cell& cell = page[mWritten];
                LLVector3d  pos  = mOrigin + mRight * (F64)cell.mAcross;
                pos.mdV[VZ] += cell.mUp;
                addPoint(pos, colors[cell.mLetter % 6], life);
            }
            else if (mWritten - page.size() < mPoints.size() && !mPoints[mWritten - page.size()]->isDead())
            {
                send(mPoints[mWritten - page.size()], life);
            }
        }
    }

    void placeText()
    {
        const LLVector3d me = gAgent.getPositionGlobal();

        // Para que lado ha mais gente, e a que distancia?
        uuid_vec_t              ids;
        std::vector<LLVector3d> people;
        LLVector3d              reader;
        F64                     distance = 0.0;
        S32                     count    = 0;
        LLWorld::getInstance()->getAvatars(&ids, &people, me, FS_TEXT_READERS);
        for (size_t i = 0; i < people.size(); ++i)
        {
            if (ids[i] != gAgentID)
            {
                LLVector3d dir = people[i] - me;
                dir.mdV[VZ] = 0.0;
                distance += dir.normalize(); // normalize() devolve o tamanho
                reader += dir;
                ++count;
            }
        }
        distance /= (F64)llmax(count, 1); // media
        if (reader.normalize() < 0.5) // ninguem, ou gente dos dois lados: a sua camera
        {
            reader = gAgentCamera.getCameraPositionGlobal() - me;
            reader.mdV[VZ] = 0.0;
            distance = reader.normalize();
            if (distance < 0.5) // mouselook: a frente do avatar
            {
                reader.setVec(LLVector3(-gAgent.getAtAxis().mV[VX], -gAgent.getAtAxis().mV[VY], 0.f));
                reader.normalize();
            }
        }

        mRight  = LLVector3d(-reader.mdV[VY], reader.mdV[VX], 0.0);
        mOrigin = me - reader * llmax((F64)FS_TEXT_DISTANCE - distance, 6.0);
        mOrigin.mdV[VZ] += FS_TEXT_HEIGHT;
        for (F64 across = -20.0; across <= 20.0; across += 10.0) // morro no caminho: sobe
        {
            const F64 land = LLWorld::getInstance()->resolveLandHeightGlobal(mOrigin + mRight * across);
            mOrigin.mdV[VZ] = llmax(mOrigin.mdV[VZ], land + 2.0);
        }
    }

    std::vector<Page> mPages;
    size_t            mPage{ 0 };        // a tela da vez
    size_t            mWritten{ 0 };     // quantas manchas dela ja foram enviadas
    F64               mPageEnd{ 0.0 };
    LLVector3d        mOrigin;           // centro da base do texto
    LLVector3d        mRight;            // direcao da escrita
    bool              mAsking{ false };  // janelinha aberta
};

// Modificado. Inicia o timer do Fun Text (chamado uma vez em LLAgent::init()).
void fsStartFunText()
{
    FSFunText::create();
}
// Fim da modificação. (Fun Text) --------------------------------------------------------------

// Modificado. (Fun LookAt) O metodo renderStar() (a estrela de raios desenhada SO na tela do
// proprio jogador) foi removido: agora so mostramos o que os outros veem (os crosshairs
// transmitidos).

void LLHUDEffectLookAt::render()
{
    if (mDebugLookAt && mSourceObject.notNull())
    {
        static LLCachedControl<bool> hide_own(gSavedPerAccountSettings, "DebugLookAtHideOwn", false);
        static LLCachedControl<bool> is_private(gSavedSettings, "PrivateLookAtTarget", false);
        if ((hide_own || is_private) && ((LLVOAvatar*)(LLViewerObject*)mSourceObject)->isSelf())
            return;

        //LLGLDisable gls_stencil(GL_STENCIL_TEST);
        LLGLDepthTest depth(GL_TRUE, GL_FALSE);  // <FS:Zi> Reduce screen clutter
        // Modificado. (Fun LookAt) A estrela de raios LOCAL foi removida de proposito: so queremos
        // ver o que os OUTROS veem (os crosshairs transmitidos); nada e desenhado so na sua tela.

        LLVector3 target = mTargetPos + ((LLVOAvatar*)(LLViewerObject*)mSourceObject)->mHeadp->getWorldPosition();
        LLColor3 lookAtColor = (*mAttentions)[mTargetType].mColor;

        // Modificado. (Fun LookAt) So desenha o nome e o crosshair (a "linha e o ponto") quando ha um
        // alvo de verdade. Ao limpar, o tipo vira LOOKAT_TARGET_NONE: a linha ja sumia (e condicionada
        // ao tipo), mas o ponto continuava desenhado no ultimo mTargetPos ate o efeito morrer. Agora o
        // ponto some junto com a linha.
        if (mTargetType != LOOKAT_TARGET_NONE)
        {
        static LLCachedControl<U32> show_names(gSavedSettings, "DebugLookAtShowNames");
        if ((show_names > 0) && !gRlvHandler.hasBehaviour(RLV_BHVR_SHOWNAMES))
        {
            // render name for crosshair
            const LLFontGL* fontp = LLFontGL::getFont(LLFontDescriptor("SansSerif", "Small", LLFontGL::NORMAL));
            LLVector3 position = target + LLVector3(0.f, 0.f, 0.3f);

            std::string name;
            LLAvatarName nameBuffer;
            if (LLAvatarNameCache::get(mSourceObject->getID(), &nameBuffer))
            {
                switch (show_names)
                {
                    case 1: // Display Name (user.name)
                        name = nameBuffer.getCompleteName();
                        break;
                    case 2: // Display Name
                        name = nameBuffer.getDisplayName();
                        break;
                    case 3: // First Last
                        name = nameBuffer.getUserNameForDisplay();
                        break;
                    default: //user.name
                        name = nameBuffer.getAccountName();
                        break;
                }
            }

            gGL.pushMatrix();
            hud_render_utf8text(name, position, *fontp, LLFontGL::NORMAL, LLFontGL::DROP_SHADOW, -0.5f * fontp->getWidthF32(name), 3.0f, lookAtColor, false);
            gGL.popMatrix();
        }

        // render crosshair
        gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);

        gGL.matrixMode(LLRender::MM_MODELVIEW);
        gGL.pushMatrix();
        gGL.translatef(target.mV[VX], target.mV[VY], target.mV[VZ]);
        // <FS:Ansariel> FIRE-16912: Draw lines for lookat targets; by Ayamo Nozaki
        //gGL.scalef(0.3f, 0.3f, 0.3f);
        gGL.scalef(0.1f, 0.1f, 0.1f);
        // </FS:Ansariel>
        gGL.begin(LLRender::LINES);
        {
            // Modificado.
            LLColor3 color;
            if (gSavedPerAccountSettings.getBOOL("MulticoloredLookAtTarget") && gAgentAvatarp->getID() == mSourceObject->getID())
            {
                ELookAtType target_type = (ELookAtType)mMulticoloredLookAtTargetIndex;
                color                   = (*mAttentions)[target_type].mColor;
            }
            else
            {
                color = (*mAttentions)[mTargetType].mColor;
            }
            // Fim da modificação.

            gGL.color3f(color.mV[VRED], color.mV[VGREEN], color.mV[VBLUE]);
            gGL.vertex3f(-1.f, 0.f, 0.f);
            gGL.vertex3f(1.f, 0.f, 0.f);

            gGL.vertex3f(0.f, -1.f, 0.f);
            gGL.vertex3f(0.f, 1.f, 0.f);

            gGL.vertex3f(0.f, 0.f, -1.f);
            gGL.vertex3f(0.f, 0.f, 1.f);

            // <FS:Ansariel> FIRE-16912: Draw lines for lookat targets; by Ayamo Nozaki
            static LLCachedControl<bool> lookAtLines(gSavedSettings, "ExodusLookAtLines", false);
            if (lookAtLines &&
                (*mAttentions)[mTargetType].mName != "None" &&
                (*mAttentions)[mTargetType].mName != "Idle" &&
                (*mAttentions)[mTargetType].mName != "AutoListen")
            {
                LLVector3 dist = ((mSourceObject->getWorldPosition()) - mTargetPos) * 10.f;

                gGL.vertex3f(0.f, 0.f, 0.f);
                gGL.vertex3f(dist.mV[VX], dist.mV[VY], dist.mV[VZ] + 0.5f);
            }
            // </FS:Ansariel>
        } gGL.end();
        gGL.popMatrix();
        } // Modificado. fecha o if (mTargetType != LOOKAT_TARGET_NONE)
    }
}

//-----------------------------------------------------------------------------
// update()
//-----------------------------------------------------------------------------
void LLHUDEffectLookAt::update()
{
    // If the target object is dead, set the target object to NULL
    if (!mTargetObject.isNull() && mTargetObject->isDead())
    {
        clearLookAtTarget();
    }

    // if source avatar is null or dead, mark self as dead and return
    if (mSourceObject.isNull() || mSourceObject->isDead())
    {
        markDead();
        return;
    }

    // make sure the proper set of avatar attention are currently being used.
    LLVOAvatar* source_avatar = (LLVOAvatar*)(LLViewerObject*)mSourceObject;
    // for now the first cut will just switch on sex. future development could adjust
    // timeouts according to avatar age and/or other features.
    mAttentions = (source_avatar->getSex() == SEX_MALE) ? &gBoyAttentions : &gGirlAttentions;
    //printf("updated to %s\n", (source_avatar->getSex() == SEX_MALE) ? "male" : "female");

    F32 time = mTimer.getElapsedTimeF32();

    // clear out the effect if time is up
    if (mKillTime != 0.f && time > mKillTime)
    {
        if (mTargetType != LOOKAT_TARGET_NONE)
        {
            clearLookAtTarget();
            // look at timed out (only happens on own avatar), so tell everyone
            setNeedsSendToSim(true);
        }
    }

    if (mTargetType != LOOKAT_TARGET_NONE)
    {
        if (calcTargetPosition())
        {
            static LLCachedControl<bool> disable_look_at(gSavedSettings, "DisableLookAtAnimation", true);
            LLMotion* head_motion = ((LLVOAvatar*)(LLViewerObject*)mSourceObject)->findMotion(ANIM_AGENT_HEAD_ROT);
            if (disable_look_at())
            {
                if (head_motion)
                {
                    ((LLVOAvatar*)(LLViewerObject*)mSourceObject)->stopMotion(ANIM_AGENT_HEAD_ROT);
                }
            }
            else if (!head_motion || head_motion->isStopped())
            {
                ((LLVOAvatar*)(LLViewerObject*)mSourceObject)->startMotion(ANIM_AGENT_HEAD_ROT);
            }
        }
    }

    // <FS:Ansariel> FIRE-12878: Don't render debug text for lookats
    //if (mDebugLookAt)
    //{
    //  ((LLVOAvatar*)(LLViewerObject*)mSourceObject)->addDebugText((*mAttentions)[mTargetType].mName);
    //}
    // </FS:Ansariel>
}

/**
 * Initializes the mTargetPos member from the current mSourceObjec and mTargetObject
 * (and possibly mTargetOffsetGlobal).
 * When mTargetObject is another avatar, it sets mTargetPos to be their eyes.
 *
 * Has the side-effect of also calling setAnimationData("LookAtPoint") with the new
 * mTargetPos on the source object which is assumed to be an avatar.
 *
 * Returns whether we successfully calculated a finite target position.
 */
bool LLHUDEffectLookAt::calcTargetPosition()
{
    LLViewerObject *target_obj = (LLViewerObject *)mTargetObject;
    LLVector3 local_offset;

    if (target_obj)
    {
        local_offset.setVec(mTargetOffsetGlobal);
    }
    else
    {
        local_offset = gAgent.getPosAgentFromGlobal(mTargetOffsetGlobal);
    }

    LLVOAvatar* source_avatar = (LLVOAvatar*)(LLViewerObject*)mSourceObject;
    if (!source_avatar->isBuilt())
        return false;

    if (target_obj && target_obj->mDrawable.notNull())
    {
        LLQuaternion target_rot;
        if (target_obj->isAvatar())
        {
            LLVOAvatar *target_av = (LLVOAvatar *)target_obj;

            bool looking_at_self = source_avatar->isSelf() && target_av->isSelf();

            // if selecting self, stare forward
            if (looking_at_self && mTargetOffsetGlobal.magVecSquared() < MIN_TARGET_OFFSET_SQUARED)
            {
                // <FS:Ansariel> 1m in front of the avatar should be enough; changed because of distance clamp
                //sets the lookat point in front of the avatar
                //mTargetOffsetGlobal.setVec(5.0, 0.0, 0.0);
                mTargetOffsetGlobal.setVec(1.0, 0.0, 0.0);
                local_offset.setVec(mTargetOffsetGlobal);
            }

            // look the other avatar in the eye. note: what happens if target is self? -MG
            mTargetPos = target_av->mHeadp->getWorldPosition();
            if (mTargetType == LOOKAT_TARGET_MOUSELOOK || mTargetType == LOOKAT_TARGET_FREELOOK)
            {
                // mouselook and freelook target offsets are absolute
                target_rot = LLQuaternion::DEFAULT;
            }
            else if (looking_at_self && gAgentCamera.cameraCustomizeAvatar())
            {
                // *NOTE: We have to do this because animation
                // overrides do not set lookat behavior.
                // *TODO: animation overrides for lookat behavior.
                target_rot = target_av->mPelvisp->getWorldRotation();
            }
            else
            {
                target_rot = target_av->mRoot->getWorldRotation();
            }
        }
        else // target obj is not an avatar
        {
            if (target_obj->mDrawable->getGeneration() == -1)
            {
                mTargetPos = target_obj->getPositionAgent();
                target_rot = target_obj->getWorldRotation();
            }
            else
            {
                mTargetPos = target_obj->getRenderPosition();
                target_rot = target_obj->getRenderRotation();
            }
        }

        mTargetPos += (local_offset * target_rot);
    }
    else // no target obj or it's not drawable
    {
        mTargetPos = local_offset;
    }

    mTargetPos -= source_avatar->mHeadp->getWorldPosition();

    if (!mTargetPos.isFinite())
        return false;

    static LLCachedControl<bool> disable_look_at(gSavedSettings, "DisableLookAtAnimation", true);
    if (disable_look_at())
    {
        source_avatar->removeAnimationData("LookAtPoint");
    }
    else
    {
        source_avatar->setAnimationData("LookAtPoint", (void*)&mTargetPos);
    }

    return true;
}
