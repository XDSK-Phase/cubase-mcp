#pragma once
// fable-16only (2026-12-23): build decisions of the project close route. No request, level or environment
// value can change them. Each is opened only by the recorded live observation named beside it.
namespace host16_project_close {
static constexpr bool kProjectWindowObserved = true;   // live item C1: one window with the recorded class and title, also when modified
static constexpr bool kSavePromptObserved = true;      // C3: class, title and owner; P130 also confirmed the drawn-button route
// 15's own rule for the title of a project window: starts with "Cubase", ends with " - <name>" (ui_ops.py:824-830). Admitted by live
// items C1 and C5: inspect_project_prompts already says for every window which rule it meets (project_title).
static constexpr bool kTitleRule15Observed = true;
static constexpr bool kProjectOpenObserved = true;     // live items O1 to O3: host16_project_open.inc
static constexpr bool kNativeOpenObserved = true;      // live item O4: open_project start=native, the application's own open call
static constexpr char kCloseOff[] = "project_close_not_enabled_on_this_build(live observation C1)";
static constexpr char kAnswerOff[] = "save_prompt_answer_not_enabled_on_this_build(live observation C3)";
static constexpr char kOpenOff[] = "open_project_not_enabled_on_this_build(live observation O1)";
static constexpr char kNativeOff[] = "native_open_not_enabled_on_this_build(live observation O4)";
static constexpr char kOpenResolver[] = "open_project with one self-made sandbox copy on 16 in a trial build: the file is handed over once and the folder question is answered";
static constexpr char kAnswerResolver[] = "inspect_project_prompts while File > Close asks about a modified self-made sandbox copy on 16: one prompt with exactly the buttons save / don't save / cancel, its owner and class";
inline bool closeEnabled() {
#ifdef HOST16_PROJECT_CLOSE_TEST_ENABLED
    return HOST16_PROJECT_CLOSE_TEST_ENABLED();
#else
    return kProjectWindowObserved;
#endif
}
inline bool titleRule15() {
#ifdef HOST16_PROJECT_CLOSE_TEST_TITLE
    return HOST16_PROJECT_CLOSE_TEST_TITLE();
#else
    return kTitleRule15Observed;
#endif
}
inline bool openEnabled() {
#ifdef HOST16_PROJECT_OPEN_TEST_ENABLED
    return HOST16_PROJECT_OPEN_TEST_ENABLED();
#else
    return kProjectOpenObserved;
#endif
}
inline bool nativeOpenEnabled() {
#ifdef HOST16_PROJECT_OPEN_TEST_NATIVE
    return HOST16_PROJECT_OPEN_TEST_NATIVE();
#else
    return openEnabled() && kNativeOpenObserved;
#endif
}
inline bool answerEnabled() {
#ifdef HOST16_PROJECT_CLOSE_TEST_ANSWER
    return HOST16_PROJECT_CLOSE_TEST_ANSWER();
#else
    return kSavePromptObserved;
#endif
}
}
