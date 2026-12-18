#include "native/SkyrimBrowserCameraPort.h"
#include "native/CameraControlLease.h"
#include "native/BrowserCameraPose.h"
#include "native/BrowserCameraPreferenceStore.h"

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>

#define SMOOTHCAM_API_COMMONLIB
#include "SmoothCamAPI.h"

namespace stui::native {


namespace {
std::optional<BrowserCameraView> captureRenderedView(RE::PlayerCamera* camera) {
    auto* rendered = RE::Main::WorldRootCamera();
    if (!camera || !camera->currentState || !rendered) return std::nullopt;
    RE::NiPoint3 origin, direction;
    if (!rendered->WindowPointToRay(512,512,origin,direction,1024,1024))
        return std::nullopt;
    const auto position = rendered->world.translate;
    return browserCameraViewFromForward({position.x,position.y,position.z},
        {direction.x,direction.y,direction.z});
}
BrowserCameraLandmarks captureLandmarks(RE::Actor* actor) {
    BrowserCameraLandmarks result;
    auto* root = actor ? actor->Get3D() : nullptr;
    if (!root) return result;
    const auto center = root->worldBound.center;
    result.boundsCenter = CameraVector{center.x,center.y,center.z};
    result.boundsRadius = root->worldBound.radius;
    const auto bone = [root](const char* name) -> std::optional<CameraVector> {
        const auto* node = root->GetObjectByName(RE::BSFixedString(name));
        if (!node) return std::nullopt;
        const auto p = node->world.translate;
        return CameraVector{p.x,p.y,p.z};
    };
    result.head=bone("NPC Head [Head]");
    result.torso=bone("NPC Spine2 [Spn2]");
    result.chest=result.torso;
    result.belly=bone("NPC Spine1 [Spn1]");
    result.pelvis=bone("NPC Pelvis [Pelv]");
    result.leftHand=bone("NPC L Hand [LHnd]");
    result.rightHand=bone("NPC R Hand [RHnd]");
    result.leftFoot=bone("NPC L Foot [Lft ]");
    result.rightFoot=bone("NPC R Foot [Rft ]");
    return result;
}
}  // namespace

struct SkyrimBrowserCameraPort::Impl {
    SmoothCamAPI::IVSmoothCam1* smoothCam{};
    int smoothCamVersion{};
    std::unique_ptr<CameraControlLease> lease;
    bool active{}, menuOnRight{true};
    std::uint32_t formId{}, openingFormId{};
    RE::BSTSmartPointer<RE::TESCameraState> savedState, freeStateOwner;
    RE::FreeCameraState* freeState{};
    RE::NiPointer<RE::NiNode> root;
    RE::NiPointer<RE::NiCamera> rendered;
    RE::ActorHandle previousTarget;
    std::optional<BrowserCameraControlSnapshot<RE::ThirdPersonState>> savedThirdControls;
    RE::NiPoint3 savedFreeTranslation;
    RE::BSTPoint2<float> savedFreeRotation, savedFreeUpDown;
    std::int16_t savedVertical{};
    bool savedRun{}, savedLock{}, savedFreeInput{}, savedBlockInput{}, inputCaptured{};
    std::optional<BrowserCameraView> opening;
    BrowserCameraView view;
    CameraVector pivot{}, openingPivot{}, baseFocus{};
    std::mutex currentPanMutex;
    std::optional<BrowserCameraPan> currentPan;
    BrowserCameraRecallStore recall;
    std::shared_ptr<BrowserCameraPreferenceStore> preferences;
    std::uint64_t preferenceGeneration{};
    bool suppressCapture{};
    bool recalledOpening{};
    std::atomic<bool> rememberCameraView{true};
};

SkyrimBrowserCameraPort::SkyrimBrowserCameraPort() : m_impl(std::make_unique<Impl>()) {}
SkyrimBrowserCameraPort::~SkyrimBrowserCameraPort() = default;

void SkyrimBrowserCameraPort::setPreferenceStore(std::shared_ptr<BrowserCameraPreferenceStore> store) {
    m_impl->preferences=std::move(store);
}
void SkyrimBrowserCameraPort::setRememberCameraViewEnabled(bool enabled) noexcept {
    m_impl->rememberCameraView.store(enabled, std::memory_order_release);
}
void SkyrimBrowserCameraPort::discard() {
    m_impl->suppressCapture=true;
    restore();
    m_impl->suppressCapture=false;
    m_impl->opening.reset();
}
void SkyrimBrowserCameraPort::setSmoothCamInterface(
    void* interfaceInstance, int version) noexcept {
    if (m_impl->active || (m_impl->lease && m_impl->lease->held())) return;
    m_impl->smoothCam = static_cast<SmoothCamAPI::IVSmoothCam1*>(interfaceInstance);
    m_impl->smoothCamVersion = version;
    if (!m_impl->smoothCam) {
        m_impl->lease.reset();
        return;
    }
    try {
    m_impl->lease = std::make_unique<CameraControlLease>(
        [this] {
            const auto result = m_impl->smoothCam->RequestCameraControl(SKSE::GetPluginHandle());
            SKSE::log::info("[CameraTrace] SmoothCam ownership result={}", static_cast<int>(result));
            if (result == SmoothCamAPI::APIResult::OK) return CameraControlResult::granted;
            if (result == SmoothCamAPI::APIResult::AlreadyGiven) {
                return CameraControlResult::alreadyOwned;
            }
            return CameraControlResult::denied;
        },
        [this] {
            (void)m_impl->smoothCam->ReleaseCameraControl(SKSE::GetPluginHandle());
        },
        [this] {
            if (m_impl->smoothCamVersion >= 2) {
                auto* v2 = static_cast<SmoothCamAPI::IVSmoothCam2*>(m_impl->smoothCam);
                (void)v2->SendToGoalPosition(
                    SKSE::GetPluginHandle(), true, false,
                    RE::PlayerCharacter::GetSingleton());
            }
        });
    } catch (...) {
        m_impl->smoothCam = nullptr;
        m_impl->lease.reset();
    }
}

bool SkyrimBrowserCameraPort::isTargetLoaded(std::uint32_t formId) {
    auto* actor = RE::TESForm::LookupByID<RE::Actor>(formId);
    return actor && actor->Is3DLoaded();
}


void SkyrimBrowserCameraPort::rememberView(std::uint32_t formId, bool menuOnRight) {
    m_impl->opening.reset();
    m_impl->openingFormId=formId;
    m_impl->menuOnRight=menuOnRight;
    if (formId != 0x14) return;
    auto* actor=RE::TESForm::LookupByID<RE::Actor>(formId);
    const auto focus=resolveBrowserCameraFocus(captureLandmarks(actor),BrowserCameraFocus::wholeBody);
    if (!actor || !actor->Is3DLoaded() || !focus) return;
    m_impl->opening=captureRenderedView(RE::PlayerCamera::GetSingleton());
    m_impl->openingPivot=*focus;
}

bool SkyrimBrowserCameraPort::begin(std::uint32_t formId, bool menuOnRight) {
    auto* actor=RE::TESForm::LookupByID<RE::Actor>(formId);
    auto* camera=RE::PlayerCamera::GetSingleton();
    if (REL::Module::IsVR() || formId != 0x14 || !actor || !actor->Is3DLoaded() ||
        !camera || !camera->cameraRoot || !camera->currentState ||
        camera->currentState->id != RE::CameraState::kThirdPerson || m_impl->active) return false;
    const auto captured=captureRenderedView(camera);
    const auto focus=resolveBrowserCameraFocus(captureLandmarks(actor),BrowserCameraFocus::wholeBody);
    auto heldFree=camera->GetRuntimeData().cameraStates[RE::CameraState::kFree];
    if (!captured || !focus || !heldFree) return false;
    if (m_impl->lease && !m_impl->lease->acquire()) return false;

    m_impl->savedState=camera->currentState;
    m_impl->freeStateOwner=heldFree;
    m_impl->freeState=static_cast<RE::FreeCameraState*>(heldFree.get());
    auto* free=m_impl->freeState;
    m_impl->savedFreeTranslation=free->translation;
    m_impl->savedFreeRotation=free->rotation;
    m_impl->savedFreeUpDown=free->zUpDown;
    m_impl->savedVertical=free->verticalDirection;
    m_impl->savedRun=free->useRunSpeed;
    m_impl->savedLock=free->lockToZPlane;
    m_impl->savedFreeInput=free->IsInputEventHandlingEnabled();
    m_impl->savedThirdControls=BrowserCameraControlSnapshot<RE::ThirdPersonState>(
        *static_cast<RE::ThirdPersonState*>(m_impl->savedState.get()));
    m_impl->previousTarget=camera->cameraTarget;
    m_impl->formId=formId;
    m_impl->menuOnRight=menuOnRight;
    m_impl->view=*captured;
    m_impl->pivot=*focus;
    m_impl->baseFocus=*focus;
    m_impl->recalledOpening=false;
    if (m_impl->rememberCameraView.load(std::memory_order_acquire)) {
        if (const auto* actorRoot=actor->Get3D()) {
            const auto p=actorRoot->world.translate;
            std::optional<BrowserCameraRecalledView> recalled;
            if (m_impl->preferences) {
                m_impl->preferenceGeneration=m_impl->preferences->generation();
                if (const auto pose=m_impl->preferences->pose(menuOnRight))
                    recalled=restoreBrowserCameraRelativePose(*pose,{p.x,p.y,p.z});
            } else {
                recalled=m_impl->recall.recall(menuOnRight,{p.x,p.y,p.z});
            }
            if (recalled) {
                m_impl->view=recalled->view;
                m_impl->pivot=recalled->pivot;
                m_impl->recalledOpening=true;
            }
        }
    }
    if (!m_impl->opening || m_impl->openingFormId != formId) {
        m_impl->opening=*captured;
        m_impl->openingPivot=*focus;
        m_impl->openingFormId=formId;
    }

    camera->ToggleFreeCameraMode(false);
    m_impl->active=camera->currentState.get()==heldFree.get();
    if (!m_impl->active) { restore(); return false; }
    m_impl->root=camera->cameraRoot;
    m_impl->rendered=RE::NiPointer<RE::NiCamera>{RE::Main::WorldRootCamera()};
    if (!m_impl->root || !m_impl->rendered) { restore(); return false; }
    free->SetInputEventHandlingEnabled(false);
    if (auto* controls=RE::PlayerControls::GetSingleton()) {
        auto& controlsData=controls->GetRuntimeData();
        m_impl->savedBlockInput=controlsData.blockPlayerInput;
        m_impl->inputCaptured=true;
        controlsData.blockPlayerInput=true;
    }
    free->translation={m_impl->view.position[0],m_impl->view.position[1],
        m_impl->view.position[2]};
    free->rotation.x=m_impl->view.pitch;
    free->rotation.y=m_impl->view.yaw;
    free->zUpDown={0,0};
    free->verticalDirection=0;
    SKSE::log::info("[CameraTrace] free-camera-v1 acquired position=({:.2f},{:.2f},{:.2f}) yaw={:.3f} pitch={:.3f}",
        captured->position[0],captured->position[1],captured->position[2],captured->yaw,captured->pitch);
    return true;
}

bool SkyrimBrowserCameraPort::control(const BrowserCameraMotion& motion) {
    auto* camera=RE::PlayerCamera::GetSingleton();
    if (!m_impl->active) return false;
    if (!isTargetLoaded(m_impl->formId) || !camera ||
        camera->currentState.get()!=m_impl->freeStateOwner.get() ||
        camera->cameraRoot!=m_impl->root || RE::Main::WorldRootCamera()!=m_impl->rendered.get() ||
        camera->cameraTarget!=m_impl->previousTarget) {
        SKSE::log::info("[CameraTrace] free-camera ownership invalidated");
        discard(); return false;
    }
    if (motion.initialFrame && m_impl->recalledOpening) {
        // The remembered view replaces only the automatic opening composition.
    } else if (motion.reset && m_impl->opening) {
        m_impl->view=*m_impl->opening;
        m_impl->pivot=m_impl->openingPivot;
        m_impl->baseFocus=m_impl->openingPivot;
    } else if (motion.focus!=BrowserCameraFocus::none) {
        auto* actor=RE::TESForm::LookupByID<RE::Actor>(m_impl->formId);
        const auto landmarks=captureLandmarks(actor);
        if (const auto focus=resolveBrowserCameraFocus(landmarks,motion.focus)) {
            m_impl->pivot=*focus;
            m_impl->baseFocus=*focus;
            const float screenX=std::isfinite(motion.frameCenterX)
                ? std::clamp(motion.frameCenterX,0.05F,0.95F) : (m_impl->menuOnRight ? 0.25F : 0.75F);
            bool framed=false;
            // Automatic first composition uses FOV body-fill distance + lateral.
            // Explicit Center keeps the captured distance and ray-based lateral.
            if (motion.initialFrame && !m_impl->recalledOpening && m_impl->rendered) {
                const auto& frustum=m_impl->rendered->GetRuntimeData2().viewFrustum;
                if (!frustum.bOrtho &&
                    std::isfinite(frustum.fRight) && frustum.fRight > 0.0F &&
                    std::isfinite(frustum.fTop) && frustum.fTop > 0.0F) {
                    const BrowserCameraFov fov{frustum.fRight, frustum.fTop};
                    if (const auto framing=computeBrowserCameraFovFraming(
                            fov, browserCameraBodyHeight(landmarks), 1.0F, screenX)) {
                        m_impl->view=frameBrowserCameraView(
                            m_impl->view, *focus, framing->distance, framing->lateral);
                        framed=true;
                    }
                }
            }
            if (!framed) {
                const auto& p=m_impl->view.position;
                const float dx=p[0]-(*focus)[0],dy=p[1]-(*focus)[1],dz=p[2]-(*focus)[2];
                const float distance=std::sqrt(dx*dx+dy*dy+dz*dz);
                RE::NiPoint3 origin,direction;
                float lateral=0;
                if (m_impl->rendered->WindowPointToRay(static_cast<int>(screenX*1024),512,
                        origin,direction,1024,1024)) {
                    const float length=direction.Length();
                    if (length>0) lateral=distance*(direction.x*std::cos(m_impl->view.yaw)-
                        direction.y*std::sin(m_impl->view.yaw))/length;
                }
                m_impl->view=centerBrowserCameraView(m_impl->view,*focus,lateral);
            }
        }
    } else {
        applyBrowserCameraMotion(m_impl->view,m_impl->pivot,motion);
    }
    if (motion.initialFrame && !m_impl->recalledOpening) {
        (void)applyBrowserCameraPan(m_impl->view, m_impl->pivot,
            {motion.initialPanX, motion.initialPanY});
    }
    if (const auto pan = browserCameraPanFromFocus(
            m_impl->view, m_impl->pivot, m_impl->baseFocus)) {
        const std::scoped_lock lock(m_impl->currentPanMutex);
        m_impl->currentPan = pan;
    }
    auto* free=m_impl->freeState;
    free->SetInputEventHandlingEnabled(false);
    free->zUpDown={0,0};
    free->verticalDirection=0;
    free->translation={m_impl->view.position[0],m_impl->view.position[1],m_impl->view.position[2]};
    free->rotation.x=m_impl->view.pitch;
    free->rotation.y=m_impl->view.yaw;
    camera->rotationInput={0,0};
    camera->translationInput={0,0,0};
    camera->zoomInput=0;
    if (auto* controls=RE::PlayerControls::GetSingleton()) controls->GetRuntimeData().blockPlayerInput=true;
    // Reassert every owned game-thread write so paused/unpaused Menu Framework
    // frames cannot leave the free-camera pose drifted by other systems.
    camera->Update();
    return true;
}

void SkyrimBrowserCameraPort::restore() {
    auto* camera=RE::PlayerCamera::GetSingleton();
    const bool owns=m_impl->active && camera &&
        camera->currentState.get()==m_impl->freeStateOwner.get() &&
        camera->cameraRoot==m_impl->root &&
        RE::Main::WorldRootCamera()==m_impl->rendered.get() &&
        camera->cameraTarget==m_impl->previousTarget;
    if (!m_impl->suppressCapture && owns && m_impl->formId == 0x14 &&
        isTargetLoaded(m_impl->formId) &&
        m_impl->rememberCameraView.load(std::memory_order_acquire)) {
        if (auto* actor=RE::TESForm::LookupByID<RE::Actor>(m_impl->formId)) {
            if (const auto* actorRoot=actor->Get3D()) {
                const auto p=actorRoot->world.translate;
                const auto observed=captureRenderedView(camera);
                if (m_impl->preferences) {
                    const auto pose=observed ? captureBrowserCameraRelativePose(
                        *observed,m_impl->pivot,{p.x,p.y,p.z}) : std::nullopt;
                    if (pose && !m_impl->preferences->remember(m_impl->menuOnRight,*pose,
                            m_impl->preferenceGeneration))
                        SKSE::log::warn("SlaveTatsUI: Player browser view not saved (write failed or cleared session)");
                } else {
                    (void)m_impl->recall.rememberObserved(m_impl->menuOnRight,
                        observed,m_impl->pivot,{p.x,p.y,p.z});
                }
            }
        }
    }
    if (owns) {
        camera->ToggleFreeCameraMode(false);
        if (m_impl->savedState && camera->currentState!=m_impl->savedState)
            camera->SetState(m_impl->savedState.get());
    }
    if (owns && m_impl->savedState && m_impl->savedThirdControls)
        m_impl->savedThirdControls->restore(
            *static_cast<RE::ThirdPersonState*>(m_impl->savedState.get()));
    if (m_impl->freeStateOwner &&
        (owns || !camera || camera->currentState.get()!=m_impl->freeStateOwner.get())) {
        auto* free=m_impl->freeState;
        free->translation=m_impl->savedFreeTranslation;
        free->rotation=m_impl->savedFreeRotation;
        free->zUpDown=m_impl->savedFreeUpDown;
        free->verticalDirection=m_impl->savedVertical;
        free->useRunSpeed=m_impl->savedRun;
        free->lockToZPlane=m_impl->savedLock;
        free->SetInputEventHandlingEnabled(m_impl->savedFreeInput);
    }
    else if (m_impl->freeStateOwner) {
        // Release our input suppression without overwriting a replacement view.
        m_impl->freeState->SetInputEventHandlingEnabled(m_impl->savedFreeInput);
    }
    if (m_impl->inputCaptured) {
        if (auto* controls=RE::PlayerControls::GetSingleton())
            controls->GetRuntimeData().blockPlayerInput=m_impl->savedBlockInput;
    }
    m_impl->inputCaptured=false;
    m_impl->active=false;
    {
        const std::scoped_lock lock(m_impl->currentPanMutex);
        m_impl->currentPan.reset();
    }
    if (m_impl->lease) m_impl->lease->release();
    m_impl->savedState.reset();
    m_impl->freeStateOwner.reset();
    m_impl->freeState=nullptr;
    m_impl->savedThirdControls.reset();
    m_impl->root=nullptr;
    m_impl->rendered=nullptr;
}
void SkyrimBrowserCameraPort::clearRememberedViews() {
    m_impl->recall.clear();
    m_impl->opening.reset();
}
std::optional<BrowserCameraPan> SkyrimBrowserCameraPort::currentPan() const noexcept {
    const std::scoped_lock lock(m_impl->currentPanMutex);
    return m_impl->currentPan;
}
}  // namespace stui::native
