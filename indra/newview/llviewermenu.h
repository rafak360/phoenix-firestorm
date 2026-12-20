/**
 * @file llviewermenu.h
 * @brief Builds menus out of objects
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

#ifndef LL_LLVIEWERMENU_H
#define LL_LLVIEWERMENU_H

#include "llmenugl.h"
#include "llsafehandle.h"
#include "lltoggleablemenu.h" // <FS:Ansariel> FIRE-7893: Detach function on inspect self toast without function
#include "piemenu.h"

class LLMessageSystem;
class LLSD;
class LLUICtrl;
class LLView;
class LLParcelSelection;
class LLObjectSelection;
class LLSelectNode;
class LLViewerObject;
class LLVector3;

// [RLVa:KB] - Checked: RLVa-2.0.0
void set_use_wireframe(bool useWireframe);
// [/RLVa:KB]

void set_god_level(U8 god_level); // Modificado.

void initialize_edit_menu();
void initialize_spellcheck_menu();
void initialize_volume_controls_callbacks(); //<FS:KC> Centralize a some of these volume panel callbacks
void init_menus();
void cleanup_menus();

void show_debug_menus(); // checks for if menus should be shown first.
void toggle_debug_menus();
void show_navbar_context_menu(LLView* ctrl, S32 x, S32 y);
void show_topinfobar_context_menu(LLView* ctrl, S32 x, S32 y);
void handle_reset_view();
void process_grant_godlike_powers(LLMessageSystem* msg, void**);

bool is_agent_mappable(const LLUUID& agent_id);

bool enable_god_full();
bool enable_god_liaison();
bool enable_god_basic();
void check_merchant_status(bool force = false);

void handle_object_touch();
bool enable_object_edit_gltf_material();
bool enable_object_open();
void handle_object_open();
void handle_object_tex_refresh(LLViewerObject* object, LLSelectNode* node);

bool visible_take_object();
bool tools_visible_take_object();
bool enable_object_take_copy();
bool enable_object_return();
bool enable_object_delete();

// Buy either contents or object itself
void handle_buy();
void handle_take(bool take_separate = false);
void handle_take_copy();
void handle_look_at_selection(const LLSD& param);
void handle_script_info();
// <FS:Ansariel> Option to try via exact position
//bool handle_zoom_to_object(const LLUUID& object_id);
bool handle_zoom_to_object(const LLUUID& object_id, const std::optional<LLVector3d>& object_pos = std::nullopt);
// </FS:Ansariel> Option to try via exact position
bool save_object_back_to_contents(LLViewerObject* object, const LLUUID& source_task_id);
// <FS:Trish> Return Separately
//void handle_object_return();
void handle_object_return(bool separate = false);
// </FS:Trish>
void handle_object_delete();
void handle_object_edit();
void handle_object_edit_gltf_material();

void handle_attachment_edit(const LLUUID& inv_item_id);
void handle_attachment_touch(const LLUUID& inv_item_id);
bool enable_attachment_touch(const LLUUID& inv_item_id);
void handle_selected_script_action(const std::string& action); // <FS> Script reset in edit floater

// <FS:Techwolf Lupindo> area search
// expose this function so other classes can call it
void handle_object_edit();
bool enable_bridge_function();
// <FS:Techwolf Lupindo>

void handle_buy_land();

// Takes avatar UUID, or if no UUID passed, uses last selected object
void handle_avatar_freeze(const LLSD& avatar_id);

// Takes avatar UUID, or if no UUID passed, uses last selected object
void handle_avatar_eject(const LLSD& avatar_id);

bool enable_freeze_eject(const LLSD& avatar_id);

// Can anyone take a free copy of the object?
// *TODO: Move to separate file
bool anyone_copy_selection(LLSelectNode* nodep);

// Is this selected object for sale?
// *TODO: Move to separate file
bool for_sale_selection(LLSelectNode* nodep);

void handle_toggle_flycam();

void handle_object_sit_or_stand();
void handle_object_sit(LLViewerObject* object, const LLVector3& offset);
void handle_object_sit(const LLUUID& object_id);
LLViewerObject* find_nearby_seat();
void handle_give_money_dialog();
bool enable_pay_object();
bool enable_buy_object();
bool handle_go_to();
bool update_grid_help();

// Convert strings to internal types
U32 render_type_from_string(std::string_view render_type);
U32 feature_from_string(std::string_view feature);
U64 info_display_from_string(std::string_view info_display);
// <FS:Techwolf Lupindo> export
bool enable_object_export();
// </FS:Techwolf Lupindo>

// <FS:Ansariel> Force HTTP features on SL
bool use_http_inventory();
bool use_http_textures();
// <FS:Ansariel>

// <FS:Ansariel> Avatar render more check for pie menu
bool check_avatar_render_mode(U32 mode);

// <FS:Ansariel> Texture refresh
void destroy_texture(const LLUUID& id);

class LLViewerMenuHolderGL : public LLMenuHolderGL
{
public:
    struct Params : public LLInitParam::Block<Params, LLMenuHolderGL::Params>
    {};

    LLViewerMenuHolderGL(const Params& p);

    virtual bool hideMenus();

    void setParcelSelection(LLSafeHandle<LLParcelSelection> selection);
    void setObjectSelection(LLSafeHandle<LLObjectSelection> selection);

    virtual const LLRect getMenuRect() const;

protected:
    LLSafeHandle<LLParcelSelection> mParcelSelection;
    LLSafeHandle<LLObjectSelection> mObjectSelection;
};

// Modificado.
class SystemDebugger final
{
private:
    SystemDebugger() {}

public:
    static void printToSystem(std::string message);
};

// Modificado.
#include "llpreviewtexture.h"
#include "llscrolllistctrl.h"
#include "llviewerpartsource.h"
class FloaterParticlesExplorer final : public LLPreviewTexture
{
    friend class LLFloaterReg;

private:
    LLScrollListCtrl*                           mParticlesList;
    std::map<LLUUID, std::pair<LLUUID, LLUUID>> mParticlesInfo;
    std::map<LLUUID, std::map<LLUUID, LLUUID>>  mParticleOwners;
    LLAvatarNameCache::callback_connection_t    mAvatarNameCallbackConnectionParticlesExplorer;
    FloaterParticlesExplorer(const LLSD& key);
    ~FloaterParticlesExplorer();
    bool        postBuild() override;
    bool        handleKeyHere(KEY key, MASK mask) override;
    LLUUID      getSelectedUUID();
    void        refresh();
    void        doubleClick();
    void        copyParticles();
    void        openOwnerProfile();
    void        onSelectParticle();
    void        onOpen(const LLSD& key) override;
    std::string createParticleScript(LLPartSysData particleSysData);
    std::string lslColor(const LLColor4& color);
    std::string lslVector(const LLVector3& vector3);
    std::string lslVector(const LLVector2& vector3);
    void        onGetOwnerNameCallback(const LLUUID& agent_id, const LLAvatarName& av_name);
};

// Modificado.
class FloaterTextureExplorer final : public LLPreviewTexture
{
    friend class LLFloaterReg;

public:
    void prepareTextures(LLViewerObject* viewerObject);
    void refresh();

private:
    LLUUID                                      mViewerObjectID;
    LLUUID                                      mDefaultViewerTextureID;
    LLScrollListCtrl*                           mTextureList;
    std::vector<LLUUID>                         mTextureUUIDs;
    std::vector<std::pair<std::string, LLUUID>> mTexturesInfo;
    LLAvatarNameCache::callback_connection_t    mAvatarNameCallbackConnectionTextureExplorer;
    FloaterTextureExplorer(const LLSD& key);
    ~FloaterTextureExplorer();
    bool   postBuild() override;
    bool   handleKeyHere(KEY key, MASK mask) override;
    LLUUID getSelectedUUID();
    void   doubleClick();
    void   openTexture();
    void   openOwnerProfile();
    void   onSelectTexture();
    void   onOpen(const LLSD& key) override;
    void   loadTexture(LLViewerObject* viewerObject, S32 index);
    void   loadTexturesRecursively(LLViewerObject* viewerObject);
    void   callbackLoadName(const LLUUID& agent_id, const LLAvatarName& av_name) override;
    void   onGetOwnerNameCallback(const LLUUID& agent_id, const LLAvatarName& av_name);
};

// Modificado.
#include "animationexplorer.h"
class FloaterAnimationExplorer final : public AnimationExplorer
{
public:
    LLVOAvatar*                                     mAvatarp;
    std::deque<RecentAnimationList::AnimationEntry> mAnimationList;
    FloaterAnimationExplorer(const LLSD& key);
    void addAnimation(const LLUUID& id, const LLUUID& playedBy);

private:
    const S32                MIN_WELL_KNOWN_JOINTS_ACCEPTABLE = 5;
    const S32                MAX_ANIMATIONS                   = 100;
    std::vector<std::string> mWellKnownJoints;
    LLCheckBoxCtrl*          mMostNotoriousJointsCheckBox;
    bool                     postBuild() override;
    void                     requestList();
    void                     update() override;
    void                     onOpen(const LLSD& key) override;
    void                     onMostNotoriousJointsCheckToggled();
    void                     updateList(F64 current_timestamp) override;
    void                     addAnimation(const LLUUID& id, const LLUUID& played_by, F64 time) override;
};

// Modificado.
#include "llpreviewanim.h"
class FloaterAnimationPlayer final : public LLPreviewAnim
{
public:
    FloaterAnimationPlayer(const LLSD& key);

private:
    bool postBuild() override;
    void draw() override;
    void refreshFromItem() override;
    void play(const LLSD& param) override;
    void onClose(bool app_quitting) override;
};

// Modificado.
#include "llpreviewsound.h"
class FloaterSoundPlayer final : public LLPreviewSound
{
public:
    FloaterSoundPlayer(const LLSD& key);

private:
    const F32 SOUND_GAIN = 1.0f;
    LLUUID    mTarget;
    bool      postBuild() override;
    void      playSound();
    void      playSoundLocally();
    void      setTarget();
    void      setTargetCallback(const uuid_vec_t& ids, const std::vector<LLAvatarName> names);
};

// Modificado.
#include "llviewerwindow.h"
class AutoClickThread final : public LLThread
{
public:
    AutoClickThread(LLUUID objectID, int intervalInMilliseconds);
    void setObjectID(LLUUID objectID) { mObjectID = objectID; }
    void setInterval(int intervalInMilliseconds) { mIntervalInMilliSeconds = intervalInMilliseconds; }

private:
    LLUUID mObjectID;
    int    mIntervalInMilliSeconds;
    void   run() override;
};

// Modificado.
class AutoClick final : public view_listener_t
{
public:
    static volatile bool sIsAutoClickOn;
    static volatile bool sIsAutoClickStarted;

private:
    bool handleEvent(const LLSD& userdata) override;
};

// Modificado.
#include "llchat.h"
#include "llchatentry.h"
class ChatBot final
{
public:
    ChatBot();
    ~ChatBot();
    BOOL                isChatBotSilent();
    BOOL                isLocalServerStarted();
    void                startLocalServer(int port, std::string mode);
    void                silenceChatBot(BOOL silent);
    void                sendMessage(LLChat chat, std::string senderId);
    void                addLocalChatHistoryEntry(LLChat chat);
    void                addIMchatHistoryEntry(LLUUID sessionId, LLChat chat);
    void                getAssistForChat(LLChatEntry* inputEditor, const LLUUID& sessionId = LLUUID::null);
    std::vector<LLChat> getChatHistoryEntries(std::vector<LLChat> chatHistory, int maxHistory);
    static void         postEventSuccess(const LLSD& data, LLChatEntry* inputEditor);
    static void         postEventFail(const LLSD& data);
    static void         showAlert(std::string message, std::string openPreferencesSearchKey = "");
    static void         callbackShowAlert(const LLSD& notification, const LLSD& response);

private:
    volatile bool mIgnoreChatBot;
    std::string   mMode;
    class ThreadSocket final : public LLThread
    {
    public:
        ThreadSocket(std::function<void(void)> function);
        void setFunction(std::function<void(void)> function);
        void run() override;

    private:
        std::function<void(void)> mFunction;
    };
    BOOL                                            startChatBotServerProcess(std::wstring args);
    std::string                                     filterName(const std::string& str);
    int                                             recv_all(SOCKET sock, void* buf, size_t buf_len);
    int                                             send_all(SOCKET sock, const void* buf, size_t buf_len);
    int                                             send_string(SOCKET sock, const std::string& msg);
    void                                            receiveLoop(); // Modificado.
    std::vector<LLChat>                             mLocalChatHistory;
    std::unordered_map<LLUUID, std::vector<LLChat>> mIMchatHistory;
    std::pair<int, std::string>                     recv_string(SOCKET sock);
    SOCKET                                          mConnectSocket;
    ThreadSocket                                    mThreadSocket;
};

// Modificado.
// ***IMPORTANT*** Do not implement this handleEvent with ChatBot class, they must be implemented separately
// since LLIMProcessing in llimprocessing.h is calling a static ChatBot it will crash the application
// because view_listener_t is null_ptr at this moment.
class ChatBotHandler final : public view_listener_t
{
private:
    bool handleEvent(const LLSD& userdata) override;
};

// Modificado.
class AutoLookAtTarget final : public view_listener_t
{
public:
    AutoLookAtTarget();
    static volatile bool sIsActive;
    class AutoLookAtTargetThread final : public LLThread
    {
    public:
        AutoLookAtTargetThread();
        ~AutoLookAtTargetThread();

    private:
        void run() override;
    };
    static AutoLookAtTargetThread sAutoLookAtTargetThread;

private:
    bool handleEvent(const LLSD& userdata) override;
};

// Modificado.
class AvatarStalk final : public view_listener_t
{
public:
    class StalkingThread final : public LLThread
    {
    public:
        LLUUID mTargetID;
        StalkingThread();
        ~StalkingThread();
        bool isRunning() { return mIsRunning; }
        void stop() { mIsRunning = false; }

    private:
        volatile bool mIsRunning; // isQuitting() has a mutex lock then it crashes application, so it needs this workaround.
        void          run() override;
    };
    static StalkingThread sStalkingThread;

private:
    bool handleEvent(const LLSD& userdata) override;
};
// Fim da modificação.

extern LLMenuBarGL*     gMenuBarView;
//extern LLView*            gMenuBarHolder;
extern LLMenuGL*        gEditMenu;
extern LLMenuGL*        gPopupMenuView;
extern LLViewerMenuHolderGL*    gMenuHolder;
extern LLMenuBarGL*     gLoginMenuBarView;

// Context menus in 3D scene
extern LLContextMenu        *gMenuAvatarSelf;
extern LLContextMenu        *gMenuAvatarOther;
extern LLContextMenu        *gMenuObject;
extern LLContextMenu        *gMenuAttachmentSelf;
extern LLContextMenu        *gMenuAttachmentOther;
extern LLContextMenu        *gMenuLand;
extern LLContextMenu        *gMenuMuteParticle;

// Needed to build menus when attachment site list available
extern LLMenuGL* gAttachSubMenu;
extern LLMenuGL* gDetachSubMenu;
extern LLMenuGL* gTakeOffClothes;
extern LLMenuGL* gDetachAvatarMenu;
extern LLMenuGL* gDetachHUDAvatarMenu;
extern LLContextMenu* gAttachScreenPieMenu;
extern LLContextMenu* gDetachScreenPieMenu;
extern LLContextMenu* gDetachHUDAttSelfMenu;
extern LLContextMenu* gAttachPieMenu;
extern LLContextMenu* gDetachPieMenu;
extern LLContextMenu* gDetachAttSelfMenu;
extern LLContextMenu* gAttachBodyPartPieMenus[9];
extern LLContextMenu* gDetachBodyPartPieMenus[9];

// <FS:Zi> Pie Menu
// Pie menus in 3D scene
extern PieMenu          *gPieMenuAvatarSelf;
extern PieMenu          *gPieMenuAvatarOther;
extern PieMenu          *gPieMenuObject;
extern PieMenu          *gPieMenuAttachmentSelf;
extern PieMenu          *gPieMenuAttachmentOther;
extern PieMenu          *gPieMenuLand;
extern PieMenu          *gPieMenuMuteParticle;

// Needed to build pie menus when attachment site list available
extern PieMenu* gPieAttachScreenMenu;
extern PieMenu* gPieDetachScreenMenu;
extern PieMenu* gPieAttachMenu;
extern PieMenu* gPieDetachMenu;
extern PieMenu* gPieAttachBodyPartMenus[PIE_MAX_SLICES];
extern PieMenu* gPieDetachBodyPartMenus[PIE_MAX_SLICES];
// <FS:Zi> Pie Menu

// <FS:Ansariel> FIRE-7893: Detach function on inspect self toast without function
extern LLToggleableMenu *gMenuInspectSelf;
extern LLContextMenu    *gInspectSelfDetachScreenMenu;
extern LLContextMenu    *gInspectSelfDetachMenu;
// </FS:Ansariel>

extern LLMenuItemCallGL* gAutorespondMenu;
extern LLMenuItemCallGL* gAutorespondNonFriendsMenu;

/*
// <FS:Zi> Dead code
extern LLMenuItemCallGL* gMutePieMenu;
extern LLMenuItemCallGL* gMuteObjectPieMenu;
extern LLMenuItemCallGL* gBuyPassPieMenu;
// </FS:Zi>
*/

#endif
