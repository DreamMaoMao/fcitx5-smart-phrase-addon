/*
 * SPDX-FileCopyrightText: 2026 fcitx5-smart-phrase-addon contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "smartphraseaddon.h"
#include <algorithm>
#include <cctype>
#include <fcitx-config/iniparser.h>
#include <fcitx-config/rawconfig.h>
#include <fcitx-utils/capabilityflags.h>
#include <fcitx-utils/event.h>
#include <fcitx-utils/fdstreambuf.h>
#include <fcitx-utils/keysym.h>
#include <fcitx-utils/log.h>
#include <fcitx-utils/standardpaths.h>
#include <fcitx-utils/utf8.h>
#include <fcitx/addonfactory.h>
#include <fcitx/addonmanager.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputpanel.h>
#include <fcitx/inputmethodengine.h>
#include <iterator>

namespace fcitx::smartphrase {

namespace {

FCITX_DEFINE_LOG_CATEGORY(smartPhrase, "smartphrase");
#define SMARTPHRASE_DEBUG() FCITX_LOGC(smartPhrase, Debug)
#define SMARTPHRASE_ERROR() FCITX_LOGC(smartPhrase, Error)

constexpr uint64_t flushIdleTime = 2ULL * 1000000ULL;
constexpr uint64_t flushRetryTime = 1ULL * 1000000ULL;

std::string extractPinyin(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (const unsigned char c : text) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            c == '\'') {
            result.push_back(static_cast<char>(std::tolower(c)));
        }
    }
    return result;
}

} // namespace

SmartPhraseAddon::SmartPhraseAddon(Instance *instance)
    : instance_(instance),
      factory_([this](InputContext &) { return new SessionProperty; }) {
    reloadConfig();
    instance_->inputContextManager().registerProperty("smartPhraseState",
                                                      &factory_);

    if (auto file =
            StandardPaths::global().open(StandardPathsType::PkgData,
                                         "pinyin/customphrase");
        file.isValid()) {
        IFDStreamBuf buffer(file.fd());
        std::istream in(&buffer);
        store_.loadCustomPhrase(in);
        SMARTPHRASE_DEBUG() << "Loaded " << store_.size()
                            << " managed hypotheses.";
    }

    watchEvents();
}

void SmartPhraseAddon::reloadConfig() {
    readAsIni(config_, "conf/smartphrase.conf");
    applyConfig();
}

void SmartPhraseAddon::setConfig(const RawConfig &config) {
    config_.load(config, true);
    safeSaveAsIni(config_, "conf/smartphrase.conf");
    applyConfig();
}

void SmartPhraseAddon::applyConfig() {
    const auto maxEntries = config_.maxEntries.value();
    store_.setMaxEntries(static_cast<std::size_t>(maxEntries));
    if (store_.dirty()) {
        scheduleFlush(true);
    }
}

SmartPhraseAddon::~SmartPhraseAddon() {
    if (flushTimer_) {
        flushTimer_->setEnabled(false);
    }
    factory_.unregister();
}

void SmartPhraseAddon::watchEvents() {
    watchers_.push_back(instance_->watchEvent(
        EventType::InputContextKeyEvent, EventWatcherPhase::PreInputMethod,
        [this](Event &event) {
            handleKeyEvent(static_cast<KeyEvent &>(event),
                           EventWatcherPhase::PreInputMethod);
        }));
    watchers_.push_back(instance_->watchEvent(
        EventType::InputContextKeyEvent, EventWatcherPhase::PostInputMethod,
        [this](Event &event) {
            handleKeyEvent(static_cast<KeyEvent &>(event),
                           EventWatcherPhase::PostInputMethod);
        }));
    watchers_.push_back(instance_->watchEvent(
        EventType::InputContextCommitString, EventWatcherPhase::PostInputMethod,
        [this](Event &event) {
            handleCommit(static_cast<CommitStringEvent &>(event));
        }));
    watchers_.push_back(instance_->watchEvent(
        EventType::InputContextUpdatePreedit,
        EventWatcherPhase::PostInputMethod, [this](Event &event) {
            auto &inputEvent = static_cast<InputContextEvent &>(event);
            handlePreedit(inputEvent.inputContext());
        }));
    for (const auto type : {EventType::InputContextFocusOut,
                            EventType::InputContextSwitchInputMethod,
                            EventType::InputContextInputMethodDeactivated,
                            EventType::InputContextDestroyed}) {
        watchers_.push_back(instance_->watchEvent(
            type, EventWatcherPhase::PostInputMethod, [this](Event &event) {
                handleContextEnd(static_cast<InputContextEvent &>(event));
            }));
    }
    watchers_.push_back(instance_->watchEvent(
        EventType::InputContextCapabilityChanged,
        EventWatcherPhase::PostInputMethod, [this](Event &event) {
            auto &capability = static_cast<CapabilityChangedEvent &>(event);
            if (capability.newFlags().testAny(
                    CapabilityFlag::PasswordOrSensitive)) {
                handleContextEnd(capability);
            }
        }));
}

bool SmartPhraseAddon::isPinyin(InputContext *inputContext) const {
    return instance_->inputMethod(inputContext) == "pinyin" &&
           !inputContext->capabilityFlags().testAny(
               CapabilityFlag::PasswordOrSensitive);
}

void SmartPhraseAddon::handleKeyEvent(KeyEvent &event,
                                      EventWatcherPhase phase) {
    if (event.isRelease()) {
        return;
    }
    lastInputTime_ = now(CLOCK_MONOTONIC);
    auto *inputContext = event.inputContext();
    if (!isPinyin(inputContext)) {
        return;
    }
    auto *state = inputContext->propertyFor(&factory_);

    if (phase == EventWatcherPhase::PreInputMethod) {
        if (!event.key().hasModifier()) {
            const auto text = Key::keySymToUTF8(event.key().sym());
            if (text.size() == 1 &&
                std::isalpha(static_cast<unsigned char>(text[0]))) {
                state->typedPinyin.push_back(
                    static_cast<char>(std::tolower(
                        static_cast<unsigned char>(text[0]))));
                return;
            }
            if (event.key().check(FcitxKey_apostrophe)) {
                state->typedPinyin.push_back('\'');
                return;
            }
        }
        if (event.key().check(FcitxKey_BackSpace)) {
            if (!state->typedPinyin.empty()) {
                state->typedPinyin.pop_back();
            }
            return;
        }
        if (event.key().check(FcitxKey_Escape)) {
            state->typedPinyin.clear();
            state->session.end();
            return;
        }
        return;
    }

    if (state->typedPinyin.empty() && !event.accepted() &&
        !event.filtered()) {
        std::optional<Observation> observation;
        if (event.key().check(FcitxKey_BackSpace)) {
            observation = state->session.observeClientBackspace();
        } else if (event.key().check(FcitxKey_Delete) ||
                   event.key().check(FcitxKey_KP_Delete)) {
            observation = state->session.observeClientDelete();
        } else if (event.key().check(FcitxKey_Left) ||
                   event.key().check(FcitxKey_KP_Left)) {
            state->session.moveCursorLeft();
        } else if (event.key().check(FcitxKey_Right) ||
                   event.key().check(FcitxKey_KP_Right)) {
            state->session.moveCursorRight();
        } else if (event.key().check(FcitxKey_Home) ||
                   event.key().check(FcitxKey_KP_Home)) {
            state->session.moveCursorHome();
        } else if (event.key().check(FcitxKey_End) ||
                   event.key().check(FcitxKey_KP_End)) {
            state->session.moveCursorEnd();
        }
        if (observation) {
            handleCorrectionCandidate(observation->candidate);
        }
    }

    auto syncedPinyin = extractPinyin(
        inputContext->inputPanel().preedit().toString());
    if (!syncedPinyin.empty()) {
        state->typedPinyin = std::move(syncedPinyin);
        state->lastPreeditPinyin = state->typedPinyin;
    }
}

void SmartPhraseAddon::handlePreedit(InputContext *inputContext) {
    if (!isPinyin(inputContext)) {
        return;
    }
    auto *state = inputContext->propertyFor(&factory_);
    auto pinyin =
        extractPinyin(inputContext->inputPanel().preedit().toString());
    if (pinyin.empty()) {
        pinyin = extractPinyin(
            inputContext->inputPanel().clientPreedit().toString());
    }
    if (!pinyin.empty()) {
        state->lastPreeditPinyin = std::move(pinyin);
    }
}

void SmartPhraseAddon::handleCommit(CommitStringEvent &event) {
    auto *inputContext = event.inputContext();
    if (!isPinyin(inputContext)) {
        return;
    }
    auto *state = inputContext->propertyFor(&factory_);
    const auto &pinyin = state->typedPinyin.empty()
                             ? state->lastPreeditPinyin
                             : state->typedPinyin;
    SMARTPHRASE_DEBUG() << "Commit pinyin='" << pinyin << "' typed='"
                        << state->typedPinyin << "' preedit='"
                        << state->lastPreeditPinyin << "' text='"
                        << event.text() << "'";
    if (auto words = parseCommit(pinyin, event.text())) {
        SMARTPHRASE_DEBUG() << "Parsed " << words->size() << " Hanzi.";
        bool orderChanged = false;
        if (auto selected =
                candidateFromCommit(pinyin, event.text())) {
            orderChanged = store_.observeSelection(*selected);
        }
        const bool confirmedWhole = store_.observeWholeCommit(*words);
        if (auto observation = state->session.observeCommit(*words)) {
            if (observation->type == ObservationType::Correction) {
                handleCorrectionCandidate(observation->candidate);
            } else {
                SMARTPHRASE_DEBUG()
                    << "Detected split commit: "
                    << observation->candidate.text;
                store_.observeSplitCommit(observation->candidate);
                scheduleFlush();
            }
        }
        if (confirmedWhole) {
            scheduleFlush(
                store_.confidenceForText(event.text()) >= 6);
        }
        if (orderChanged) {
            scheduleFlush(true);
        }
    } else {
        state->session.end();
    }
    state->typedPinyin.clear();
    state->lastPreeditPinyin.clear();
}

void SmartPhraseAddon::handleContextEnd(InputContextEvent &event) {
    auto *state = event.inputContext()->propertyFor(&factory_);
    state->typedPinyin.clear();
    state->lastPreeditPinyin.clear();
    state->session.end();
}

void SmartPhraseAddon::handleCorrectionCandidate(
    const Candidate &candidate) {
    const bool promoted = store_.observeCorrection(candidate);
    SMARTPHRASE_DEBUG() << "Correction hypothesis " << candidate.text
                        << "/" << candidate.pinyin << " confidence="
                        << store_.confidenceForText(candidate.text);
    if (promoted) {
        scheduleFlush(true);
    }
}

void SmartPhraseAddon::scheduleFlush(bool urgent) {
    urgentFlush_ = urgentFlush_ || urgent;
    const auto delay = urgent ? 0ULL : flushIdleTime;
    const auto due = now(CLOCK_MONOTONIC) + delay;
    if (!flushTimer_) {
        flushTimer_ = instance_->eventLoop().addTimeEvent(
            CLOCK_MONOTONIC, due, 0,
            [this](EventSourceTime *timer, uint64_t) {
                const auto current = now(CLOCK_MONOTONIC);
                if (!urgentFlush_ &&
                    current - lastInputTime_ < flushIdleTime) {
                    timer->setNextInterval(flushRetryTime);
                    timer->setOneShot();
                    return true;
                }
                if (!flushNow()) {
                    timer->setNextInterval(flushRetryTime);
                    timer->setOneShot();
                    return true;
                }
                timer->setEnabled(false);
                urgentFlush_ = false;
                return true;
            });
        flushTimer_->setOneShot();
    } else {
        flushTimer_->setNextInterval(delay);
        flushTimer_->setOneShot();
        flushTimer_->setEnabled(true);
    }
}

bool SmartPhraseAddon::flushNow() {
    if (!store_.dirty()) {
        SMARTPHRASE_DEBUG() << "Flush skipped: no changes.";
        return true;
    }
    const auto currentContent = readCustomPhrase();
    bool saved = false;
    const auto &standardPath = StandardPaths::global();
    saved = standardPath.safeSave(
        StandardPathsType::PkgData, "pinyin/customphrase",
        [this, &currentContent](int fd) {
            OFDStreamBuf buffer(fd);
            std::ostream out(&buffer);
            try {
                store_.saveCustomPhrase(out, currentContent);
                return static_cast<bool>(out);
            } catch (const std::exception &e) {
                SMARTPHRASE_ERROR()
                    << "Failed to save smart phrase entries: " << e.what();
                return false;
            }
        });
    if (saved) {
        SMARTPHRASE_DEBUG() << "Saved managed hypotheses and reloading "
                               "pinyin custom phrases.";
        reloadPinyinCustomPhrase();
    } else {
        SMARTPHRASE_ERROR() << "Failed to save customphrase.";
    }
    return saved;
}

std::string SmartPhraseAddon::readCustomPhrase() {
    auto file =
        StandardPaths::global().open(StandardPathsType::PkgData,
                                     "pinyin/customphrase");
    if (!file.isValid()) {
        return {};
    }
    IFDStreamBuf buffer(file.fd());
    std::istream in(&buffer);
    return {std::istreambuf_iterator<char>(in),
            std::istreambuf_iterator<char>()};
}

void SmartPhraseAddon::reloadPinyinCustomPhrase() {
    auto *pinyin = instance_->addonManager().addon("pinyin", true);
    if (!pinyin) {
        return;
    }
    RawConfig config;
    pinyin->setSubConfig("customphrase", config);
}

void SmartPhraseAddon::save() {
    if (!expiryChecked_) {
        expiryChecked_ = true;
        store_.pruneExpired();
    }
    if (!flushNow()) {
        SMARTPHRASE_ERROR() << "Failed to flush smart phrase entries.";
    }
}

class SmartPhraseAddonFactory final : public AddonFactory {
public:
    AddonInstance *create(AddonManager *manager) override {
        return new SmartPhraseAddon(manager->instance());
    }
};

} // namespace fcitx::smartphrase

FCITX_ADDON_FACTORY_V2(smartphrase,
                       fcitx::smartphrase::SmartPhraseAddonFactory)
