/*
 * SPDX-FileCopyrightText: 2026 fcitx5-smart-phrase-addon contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#ifndef _FCITX_SMARTPHRASEADDON_H_
#define _FCITX_SMARTPHRASEADDON_H_

#include "smartphrase.h"
#include <fcitx-utils/eventloopinterface.h>
#include <fcitx-utils/handlertable.h>
#include <fcitx/addoninstance.h>
#include <fcitx/event.h>
#include <fcitx/inputcontextproperty.h>
#include <fcitx/instance.h>
#include <memory>
#include <string>
#include <vector>

namespace fcitx::smartphrase {

class SessionProperty : public InputContextProperty {
public:
    std::string typedPinyin;
    std::string lastPreeditPinyin;
    Session session;
};

class SmartPhraseAddon final : public AddonInstance {
public:
    explicit SmartPhraseAddon(Instance *instance);
    ~SmartPhraseAddon() override;

    void save() override;

private:
    void watchEvents();
    void handleKeyEvent(KeyEvent &event, EventWatcherPhase phase);
    void handleCommit(CommitStringEvent &event);
    void handlePreedit(InputContext *inputContext);
    void handleContextEnd(InputContextEvent &event);
    void handleCorrectionCandidate(const Candidate &candidate);
    void scheduleFlush(bool urgent = false);
    bool flushNow();
    std::string readCustomPhrase();
    void reloadPinyinCustomPhrase();
    bool isPinyin(InputContext *inputContext) const;

    Instance *instance_;
    FactoryFor<SessionProperty> factory_;
    Store store_;
    uint64_t lastInputTime_ = now(CLOCK_MONOTONIC);
    std::unique_ptr<EventSourceTime> flushTimer_;
    std::vector<std::unique_ptr<HandlerTableEntry<EventHandler>>> watchers_;
    bool urgentFlush_ = false;
    bool expiryChecked_ = false;
};

} // namespace fcitx::smartphrase

#endif
