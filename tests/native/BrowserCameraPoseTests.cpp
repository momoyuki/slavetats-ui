#include "native/BrowserCameraPose.h"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
namespace {
void expect(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
bool near(float a, float b) { return std::abs(a - b) < 0.001F; }
void currentPanCanBecomeOpeningPan() {
    using namespace stui::native;
    BrowserCameraView view{{0, -150, 80}, 0, 0};
    CameraVector pivot{0, 0, 80};
    const CameraVector baseFocus = pivot;
    expect(applyBrowserCameraPan(view, pivot, {25, -12}),
        "valid opening pan should translate camera and pivot together");
    const auto current = browserCameraPanFromFocus(view, pivot, baseFocus);
    expect(current && near(current->x, 25) && near(current->y, -12),
        "displayed current pan should match applied opening pan");
    expect(near(view.position[0], 25) && near(view.position[2], 68),
        "pan should preserve camera distance from pivot");
    const auto before = view;
    expect(!applyBrowserCameraPan(view, pivot, {501, 0}) && view == before,
        "out-of-range pan should not move the camera");
}
struct FakeNativeState {
    std::array<float, 2> freeRotation{};
    bool freeRotationEnabled{};
    std::array<float, 3> posOffsetExpected{}, posOffsetActual{};
    float targetZoomOffset{}, currentZoomOffset{};
    bool operator==(const FakeNativeState&) const = default;
};
void controlsRestoreAfterViewReplacement() {
    using namespace stui::native;
    FakeNativeState original{{0.2F, 0.3F}, false, {1, 2, 3}, {4, 5, 6}, 0.7F, 0.8F};
    const BrowserCameraControlSnapshot<FakeNativeState> saved(original);
    auto captured = original;
    captured.freeRotationEnabled = true;
    captured.freeRotation = {1, 1};
    captured.posOffsetExpected = {9, 9, 9};
    captured.posOffsetActual = {8, 8, 8};
    captured.targetZoomOffset = captured.currentZoomOffset = 0;
    FakeNativeState replacement{};
    const auto replacementBefore = replacement;
    saved.restore(captured);
    expect(captured == original, "all written controls must restore on the captured state");
    expect(replacement == replacementBefore, "replacement camera state must remain untouched");
}
void capturedOffsetsSurviveCameraOwnershipCleanup() {
    using namespace stui::native;
    FakeNativeState state{{-2.776F, 0.161F}, true,
        {25.0F, -157.67F, -24.86F}, {25.0F, -157.67F, -24.86F}, 0.025F, 0.025F};
    const BrowserCameraControlSnapshot<FakeNativeState> saved(state);
    // SmoothCam's first update after ownership resets native shoulder offsets.
    state.posOffsetExpected = state.posOffsetActual = {30.0F, 0.0F, -10.0F};
    state.freeRotation = {-2.8F, 0.2F};
    state.targetZoomOffset = 0.05F;
    saved.preserveOffsets(state);
    expect(state.posOffsetExpected == saved.expectedOffset &&
        state.posOffsetActual == saved.actualOffset,
        "ownership cleanup must not replace captured framing offsets");
    expect(state.freeRotation == std::array<float, 2>{-2.8F, 0.2F} &&
        state.targetZoomOffset == 0.05F,
        "preserving framing must not undo the user's orbit or zoom");
    saved.restore(state);
    expect(state.targetZoomOffset == 0.025F,
        "closing must still restore the original zoom after framing preservation");
    FakeNativeState easing{{0, 0}, true, {30, 0, -10}, {25, -157, -25}, 0.025F, 0.025F};
    const BrowserCameraControlSnapshot<FakeNativeState> easingSaved(easing);
    easingSaved.preserveOffsets(easing);
    expect(easing.posOffsetExpected == easingSaved.actualOffset &&
        easing.posOffsetActual == easingSaved.actualOffset,
        "unfinished interpolation must freeze at actual framing without a repeated easing step");
    easingSaved.restore(easing);
    expect(easing.posOffsetExpected == easingSaved.expectedOffset &&
        easing.posOffsetActual == easingSaved.actualOffset,
        "close must restore distinct expected and actual offsets exactly");
}
void stateHandoffAndGestures() {
    using namespace stui::native;
    const auto initial = browserCameraStateFromNative(1.3F, 0.3F, 0.4F, true);
    expect(advanceBrowserCameraState(initial, 0, 0, 0) == initial,
        "idle refresh must not drift captured controls");
    const auto moved = advanceBrowserCameraState(initial, 10, 10, 1);
    expect(moved.yaw > initial.yaw && moved.pitch > initial.pitch,
        "drag intent must change both native rotation controls");
    expect(moved.zoom < initial.zoom, "wheel forward must reduce native distance");
    auto bounded = advanceBrowserCameraState({0, 0, 0.5F}, 10000, 10000, 10000);
    expect(near(bounded.yaw, 0.48F) && near(bounded.pitch, 0.48F),
        "single pointer spikes must be bounded");
    for (int i = 0; i < 100; ++i)
        bounded = advanceBrowserCameraState(bounded, 80, 80, 3);
    expect(bounded.pitch <= 1.2F && bounded.zoom == 0,
        "native pitch and zoom must remain bounded");
    expect(advanceBrowserCameraState(initial,
        std::numeric_limits<float>::quiet_NaN(), 0, 0) == initial,
        "nonfinite input must not corrupt native camera state");
}
void nativeHandoffDoesNotReinterpretControls() {
    using namespace stui::native;
    const auto initial = browserCameraStateFromNative(3.122F, 0.0F, -0.2F, true);
    expect(initial.yaw == 3.122F && initial.pitch == 0 && initial.zoom == -0.2F,
        "handoff must preserve native free rotation and signed zoom exactly");
    const auto horizontal = advanceBrowserCameraState(initial, 9, 0, 0);
    expect(horizontal.pitch == initial.pitch && horizontal.zoom == initial.zoom,
        "horizontal drag must not change native pitch or signed zoom");
    expect(advanceBrowserCameraState(initial, 0, 0, 0) == initial,
        "idle refresh must retain negative native zoom");
    const auto inactive = browserCameraStateFromNative(2, 1, -0.125F, false);
    expect(inactive.yaw == 0 && inactive.pitch == 0 && inactive.zoom == -0.125F,
        "enabling native free look must ignore stale disabled rotation inputs");
    auto zoomed = advanceBrowserCameraState(initial, 0, 0, -1);
    expect(zoomed.zoom > initial.zoom, "wheel backward must increase signed zoom");
    for (int i = 0; i < 100; ++i)
        zoomed = advanceBrowserCameraState(zoomed, 0, 0, 3);
    expect(zoomed.zoom == initial.zoom,
        "zoom minimum must stay at captured negative baseline across gestures");
    const auto extreme = browserCameraStateFromNative(3.2F, 1.3F, -0.2F, true);
    expect(advanceBrowserCameraState(extreme, 0, 0, 0) == extreme,
        "zero input must not normalize native angles or clamp original pitch");
    const auto seam = advanceBrowserCameraState(initial, 10, 0, 0);
    expect(seam.yaw > initial.yaw,
        "crossing pi must retain continuous yaw for native interpolation");
}
void focusUsesBonesAndScaledBounds() {
    using namespace stui::native;
    BrowserCameraLandmarks body;
    body.boundsCenter = CameraVector{10, 20, 80};
    body.boundsRadius = 80;
    body.head = CameraVector{10, 20, 155};
    body.leftFoot = CameraVector{5, 20, 5};
    body.rightFoot = CameraVector{15, 20, 5};
    expect(resolveBrowserCameraFocus(body, BrowserCameraFocus::face) == body.head,
        "face focus must use the actual head bone");
    expect(resolveBrowserCameraFocus(body, BrowserCameraFocus::wholeBody) == body.boundsCenter,
        "whole body focus must use the midpoint of head and feet");
    body.head.reset();
    const auto shortHead = resolveBrowserCameraFocus(body, BrowserCameraFocus::face);
    body.boundsCenter = CameraVector{10, 20, 160};
    body.boundsRadius = 160;
    const auto tallHead = resolveBrowserCameraFocus(body, BrowserCameraFocus::face);
    expect(shortHead && tallHead && (*tallHead)[2] > (*shortHead)[2] * 1.8F,
        "missing-bone fallback must scale with the actor bounds");
    body.boundsRadius = std::numeric_limits<float>::quiet_NaN();
    expect(!resolveBrowserCameraFocus(body, BrowserCameraFocus::face),
        "invalid bounds must not produce a fabricated pivot");
}
void worldCameraMotionIsContinuous() {
    using namespace stui::native;
    BrowserCameraView view{{25, -200, 80}, 0, 0};
    CameraVector focus{0, 0, 80};
    const auto initial = view;
    applyBrowserCameraMotion(view, focus, {});
    expect(view == initial, "no input must preserve the actual world camera view");
    const auto originalFocus = focus;
    applyBrowserCameraMotion(view, focus, {.panX = 10, .panY = 20});
    expect(near(view.position[0] - initial.position[0], focus[0] - originalFocus[0]) &&
        near(view.position[2] - initial.position[2], focus[2] - originalFocus[2]),
        "pan must move camera and pivot together without changing orientation");
    expect(view.yaw == 0 && view.pitch == 0, "pan must not rotate the camera");
    const float beforeDistance = std::abs(view.position[1] - focus[1]);
    applyBrowserCameraMotion(view, focus, {.zoom = 1});
    expect(std::abs(view.position[1] - focus[1]) < beforeDistance,
        "wheel forward must approach the active focus");
    const auto centered = centerBrowserCameraView(initial, originalFocus, 0.0F);
    expect(centered.position[0] == 0 && centered.yaw == initial.yaw,
        "Center must align focus without resetting orientation");
    const BrowserCameraView straight{{0, -200, 80}, 0, 0};
    const CameraVector bodyFocus{0, 0, 80};
    const auto frameLeft = centerBrowserCameraView(straight, bodyFocus, -40.0F);
    const auto frameRight = centerBrowserCameraView(straight, bodyFocus, 40.0F);
    const auto distanceToBody = [&](const BrowserCameraView& framed) {
        const auto dx = framed.position[0] - bodyFocus[0];
        const auto dy = framed.position[1] - bodyFocus[1];
        const auto dz = framed.position[2] - bodyFocus[2];
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    };
    expect(frameLeft.position[0] > 0 && frameRight.position[0] < 0 &&
        near(distanceToBody(frameLeft), 200.0F) &&
        near(distanceToBody(frameRight), 200.0F) &&
        frameLeft.yaw == straight.yaw && frameRight.pitch == straight.pitch,
        "side framing must mirror placement while preserving distance and angle");
    const BrowserCameraView angled{{-54000, -78000, -2400}, 2.3F, -0.4F};
    const auto roundTrip = browserCameraViewFromForward(angled.position, browserCameraForward(angled));
    expect(roundTrip && near(roundTrip->yaw, angled.yaw) && near(roundTrip->pitch, angled.pitch),
        "native forward/pitch conversion must round trip without flipping vertical direction");
    expect(!browserCameraViewFromForward(angled.position, {0, 0, 0}),
        "invalid orientation must not start a camera session");
}
void sessionRecallFollowsThePlayerWithoutKeepingWorldCoordinates() {
    using namespace stui::native;
    const BrowserCameraView view{{125, -180, 90}, 0.4F, -0.2F};
    const CameraVector pivot{100, 20, 80};
    const auto remembered = captureBrowserCameraRelativePose(view, pivot, {100, 0, 0});
    expect(remembered.has_value(), "valid owned view must be remembered");
    const auto restored = restoreBrowserCameraRelativePose(*remembered, {300, 50, 10});
    expect(restored && restored->view.position == CameraVector{325, -130, 100} &&
        restored->pivot == CameraVector{300, 70, 90} &&
        restored->view.yaw == 0.4F && restored->view.pitch == -0.2F,
        "recall must preserve orbit, focus and distance relative to moved Player");
    auto invalid = view;
    invalid.position[0] = std::numeric_limits<float>::quiet_NaN();
    expect(!captureBrowserCameraRelativePose(invalid, pivot, {100, 0, 0}),
        "nonfinite view must not replace a remembered camera pose");
}
void fovFramingScalesWithFrustumAndSide() {
    using namespace stui::native;
    BrowserCameraLandmarks body;
    body.head = CameraVector{0, 0, 160};
    body.leftFoot = CameraVector{-10, 0, 10};
    body.rightFoot = CameraVector{10, 0, 10};
    expect(near(browserCameraBodyHeight(body), 150.0F),
        "body height must use head-to-feet span when bones exist");
    body.head.reset();
    body.boundsRadius = 80;
    expect(near(browserCameraBodyHeight(body), 160.0F),
        "missing head/feet must fall back to bounds diameter");
    expect(browserCameraBodyHeight({}) == 0.0F,
        "empty landmarks must not invent a body height");
    body.boundsRadius = std::numeric_limits<float>::max();
    expect(browserCameraBodyHeight(body) == 0.0F,
        "overflowing bounds diameter must not return infinity");

    const BrowserCameraFov fov{0.8F, 0.5F};
    const auto left = computeBrowserCameraFovFraming(fov, 128.0F, 1.0F, 0.25F);
    const auto right = computeBrowserCameraFovFraming(fov, 128.0F, 1.0F, 0.75F);
    expect(left && right && near(left->distance, right->distance),
        "left/right framing must share the same FOV body-fill distance");
    expect(left->distance > 100.0F && left->lateral < 0.0F && right->lateral > 0.0F,
        "menu-right composition places the actor left; menu-left places right");
    expect(near(left->lateral, -right->lateral),
        "side laterals must mirror around the optical axis");
    const auto taller = computeBrowserCameraFovFraming(fov, 256.0F, 1.0F, 0.25F);
    expect(taller && near(taller->distance, left->distance * 2.0F),
        "distance must scale linearly with body height");
    const auto zoomed = computeBrowserCameraFovFraming(fov, 128.0F, 0.5F, 0.25F);
    expect(zoomed && near(zoomed->distance, left->distance * 0.5F),
        "zoom must scale the FOV framing distance");
    expect(!computeBrowserCameraFovFraming({0.0F, 0.5F}, 128.0F, 1.0F, 0.25F),
        "non-positive frustum tangents must be rejected");
    const float nanValue = std::numeric_limits<float>::quiet_NaN();
    const float infValue = std::numeric_limits<float>::infinity();
    expect(!computeBrowserCameraFovFraming({nanValue, 0.5F}, 128.0F, 1.0F, 0.25F),
        "NaN horizontal frustum tangent must be rejected");
    expect(!computeBrowserCameraFovFraming({0.8F, infValue}, 128.0F, 1.0F, 0.25F),
        "infinite vertical frustum tangent must be rejected");
    expect(!computeBrowserCameraFovFraming({10.1F, 0.5F}, 128.0F, 1.0F, 0.25F),
        "extreme horizontal frustum tangent must be rejected");
    expect(!computeBrowserCameraFovFraming({0.8F, 10.1F}, 128.0F, 1.0F, 0.25F),
        "extreme vertical frustum tangent must be rejected");
    expect(!computeBrowserCameraFovFraming({0.8F, 10.0F}, 10.0F, 0.5F, 0.25F),
        "FOV framing closer than minimum distance must be rejected");
    expect(!computeBrowserCameraFovFraming({0.8F, 0.001F}, 128.0F, 1.0F, 0.25F),
        "FOV framing farther than maximum distance must be rejected");
    expect(!computeBrowserCameraFovFraming({10.0F, 0.05F}, 128.0F, 1.0F, 0.25F),
        "FOV framing exceeding maximum lateral offset must be rejected");
    expect(!computeBrowserCameraFovFraming(fov, 128.0F, 1.0F, 0.0F),
        "edge frame centers must be rejected");
    expect(!computeBrowserCameraFovFraming(fov, 0.5F, 1.0F, 0.25F),
        "tiny body height must be rejected");

    BrowserCameraView view{{0, -40, 80}, 0.0F, 0.1F};
    const CameraVector focus{0, 0, 80};
    const auto framed = frameBrowserCameraView(view, focus, left->distance, left->lateral);
    expect(framed.yaw == view.yaw && framed.pitch == view.pitch,
        "FOV framing must preserve the captured orientation");
    const auto forward = browserCameraForward(framed);
    const CameraVector cameraRight{std::cos(framed.yaw), -std::sin(framed.yaw), 0.0F};
    float depth = 0.0F;
    float alongRight = 0.0F;
    for (int i = 0; i < 3; ++i) {
        const float delta = focus[i] - framed.position[i];
        depth += delta * forward[i];
        alongRight += delta * cameraRight[i];
    }
    expect(near(depth, left->distance),
        "FOV framing must keep view-axis depth equal to body-fill distance");
    expect(near(alongRight, left->lateral),
        "FOV framing must keep lateral at the FOV depth, not a shrunk radial depth");
    const float dx = framed.position[0] - focus[0];
    const float dy = framed.position[1] - focus[1];
    const float dz = framed.position[2] - focus[2];
    const float radial = std::sqrt(dx * dx + dy * dy + dz * dz);
    expect(near(radial, std::sqrt(left->distance * left->distance +
            left->lateral * left->lateral)),
        "radial separation must be hypotenuse of view-axis depth and lateral");
    expect(radial > left->distance + 1.0F,
        "non-zero lateral must make radial larger than view-axis depth");
    const auto wronglyRadial = centerBrowserCameraView(
        frameBrowserCameraView(view, focus, left->distance, 0.0F), focus, left->lateral);
    float wrongDepth = 0.0F;
    for (int i = 0; i < 3; ++i) {
        wrongDepth += (focus[i] - wronglyRadial.position[i]) * forward[i];
    }
    expect(wrongDepth < left->distance - 1.0F,
        "routing FOV lateral through radial center must shrink view-axis depth");
    expect(framed.position[0] > 0.0F,
        "negative lateral must move the camera right so the actor sits left");
    // At the kept view-axis depth, frameCenterX maps to the intended screen offset.
    expect(near(alongRight / (fov.tanHalfWidth * depth), -0.5F),
        "menu-right first composition must keep actor at frameCenterX 0.25");
    const auto unchanged = frameBrowserCameraView(view, focus,
        std::numeric_limits<float>::quiet_NaN(), 0.0F);
    expect(unchanged == view, "invalid FOV distance must leave the view untouched");
    expect(frameBrowserCameraView(view, focus, left->distance, 5000.1F) == view,
        "positive out-of-range lateral must leave the view untouched");
    expect(frameBrowserCameraView(view, focus, left->distance, -5000.1F) == view,
        "negative out-of-range lateral must leave the view untouched");
}
void sessionRecallKeepsSidesSeparateAndClearsOnGameReset() {
    using namespace stui::native;
    BrowserCameraRecallStore recall;
    const BrowserCameraView left{{10, -100, 80}, 0.2F, 0.1F};
    const BrowserCameraView right{{-10, -200, 90}, -0.3F, -0.1F};
    expect(recall.rememberObserved(false, left, {0, 0, 80}, {0, 0, 0}),
        "valid left view must be stored");
    expect(!recall.recall(true, {0, 0, 0}),
        "left view must not populate the right side");
    expect(recall.rememberObserved(true, right, {0, 0, 80}, {0, 0, 0}),
        "valid right view must be stored");
    expect(recall.recall(false, {0, 0, 0})->view == left &&
        recall.recall(true, {0, 0, 0})->view == right,
        "each side must retain its last view independently");
    auto invalid = left;
    invalid.yaw = std::numeric_limits<float>::infinity();
    expect(!recall.rememberObserved(false, invalid, {0, 0, 80}, {0, 0, 0}) &&
        recall.recall(false, {0, 0, 0})->view == left,
        "invalid capture must preserve the previous valid view");
    expect(!recall.rememberObserved(false, std::nullopt, {0, 0, 80}, {0, 0, 0}) &&
        recall.recall(false, {0, 0, 0})->view == left,
        "missing rendered pose must retain the last visible view");
    const BrowserCameraView observed{{30, -120, 82}, 0.5F, 0.2F};
    expect(recall.rememberObserved(false, observed, {0, 0, 80}, {0, 0, 0}) &&
        recall.recall(false, {0, 0, 0})->view == observed,
        "recall must use the observed view even when it differs from prior commands");
    recall.clear();
    expect(!recall.recall(false, {0, 0, 0}) &&
        !recall.recall(true, {0, 0, 0}),
        "loading another game must remove both remembered views");
}
void detailedZonesAndFlip180RotateAroundFocus() {
    using namespace stui::native;
    BrowserCameraLandmarks boneLandmarks;
    boneLandmarks.head = CameraVector{0, 0, 120};
    boneLandmarks.chest = CameraVector{0, 0, 95};
    boneLandmarks.belly = CameraVector{0, 0, 78};
    boneLandmarks.pelvis = CameraVector{0, 0, 62};
    expect(resolveBrowserCameraFocus(boneLandmarks, BrowserCameraFocus::chest) ==
               std::optional<CameraVector>{{0, 0, 95}},
        "chest focus should use chest bone");
    expect(resolveBrowserCameraFocus(boneLandmarks, BrowserCameraFocus::belly) ==
               std::optional<CameraVector>{{0, 0, 78}},
        "belly focus should use belly bone");
    expect(resolveBrowserCameraFocus(boneLandmarks, BrowserCameraFocus::hip) ==
               std::optional<CameraVector>{{0, 0, 62}},
        "hip focus should use pelvis bone");

    BrowserCameraLandmarks boundsOnly;
    boundsOnly.boundsCenter = CameraVector{0, 0, 60};
    boundsOnly.boundsRadius = 50.0F;
    const auto chestFallback = resolveBrowserCameraFocus(boundsOnly, BrowserCameraFocus::chest);
    const auto bellyFallback = resolveBrowserCameraFocus(boundsOnly, BrowserCameraFocus::belly);
    const auto hipFallback = resolveBrowserCameraFocus(boundsOnly, BrowserCameraFocus::hip);
    expect(chestFallback && bellyFallback && hipFallback &&
        (*chestFallback)[2] > (*bellyFallback)[2] &&
        (*bellyFallback)[2] > (*hipFallback)[2],
        "fallback bounds ordering must preserve chest > belly > hip height");

    BrowserCameraView view{{12.0F, -100.0F, 95.0F}, 0.2F, 0.1F};
    CameraVector focus{0.0F, 0.0F, 95.0F};
    const BrowserCameraMotion flip{.flip180 = true};
    expect(!flip.empty(), "flip180 motion must not be considered empty");
    applyBrowserCameraMotion(view, focus, flip);
    expect(near(view.position[0], -12.0F) && near(view.position[1], 100.0F) &&
        near(view.position[2], 95.0F),
        "flip180 must mirror horizontal offset around focus while keeping height");
    expect(near(view.pitch, 0.1F), "flip180 must preserve pitch");
    expect(near(std::sin(view.yaw), -std::sin(0.2F)) &&
        near(std::cos(view.yaw), -std::cos(0.2F)),
        "flip180 must rotate yaw by 180 degrees");
}
}
int main() {
    try {
        {
            using namespace stui::native;
            expect(!captureBrowserCameraRelativePose({{5000, 0, 80}, 0, 0},
                {0, 0, 80}, {0, 0, 0}), "saved camera offsets must be bounded");
            expect(!restoreBrowserCameraRelativePose({{0, -100, 80}, {0, 0, 80}, 0, 2},
                {0, 0, 0}), "saved pitch must reject out-of-range values");
        }
        currentPanCanBecomeOpeningPan();
        stateHandoffAndGestures();
        controlsRestoreAfterViewReplacement();
        nativeHandoffDoesNotReinterpretControls();
        capturedOffsetsSurviveCameraOwnershipCleanup();
        focusUsesBonesAndScaledBounds();
        worldCameraMotionIsContinuous();
        fovFramingScalesWithFrustumAndSide();
        sessionRecallFollowsThePlayerWithoutKeepingWorldCoordinates();
        sessionRecallKeepsSidesSeparateAndClearsOnGameReset();
        detailedZonesAndFlip180RotateAroundFocus();
        std::cout << "PASS native browser camera controls\n";
    } catch (const std::exception& error) {
        std::cerr << "FAIL " << error.what() << '\n';
        return 1;
    }
}
