/*
 * SPDX-FileCopyrightText: 2026 fcitx5-smart-phrase-addon contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#ifndef _FCITX_SMARTPHRASE_H_
#define _FCITX_SMARTPHRASE_H_

#include <cstdint>
#include <istream>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <libime/core/historybigram.h>

namespace fcitx::smartphrase {

struct Unit {
    std::string word;
    std::string encodedPinyin;
};

struct Candidate {
    std::string text;
    std::string pinyin;
    std::string encodedPinyin;
    int confidence = 0;
};

enum class ObservationType { Correction, Split };

struct Observation {
    Candidate candidate;
    ObservationType type;
};

class Session {
public:
    std::optional<Observation>
    observeCommit(const std::vector<libime::HistoryBigram::WordWithCode>
                      &selectedWords);
    std::optional<Observation> observeClientBackspace();
    std::optional<Observation> observeClientDelete();
    void moveCursorLeft();
    void moveCursorRight();
    void moveCursorHome();
    void moveCursorEnd();
    void end();

    static std::optional<std::vector<Unit>>
    splitWords(const std::vector<libime::HistoryBigram::WordWithCode> &words);
    static std::optional<Candidate>
    makeCandidate(const std::vector<Unit> &units);

private:
    std::optional<Observation>
    currentCandidate(ObservationType type) const;
    void trim();

    std::vector<Unit> units_;
    size_t cursor_ = 0;
    bool corrected_ = false;
};

class Store {
public:
    void setMaxEntries(std::size_t maxEntries);

    bool observeCorrection(const Candidate &candidate);
    bool observeWholeCommit(
        const std::vector<libime::HistoryBigram::WordWithCode> &words);
    bool observeSplitCommit(const Candidate &candidate);
    bool observeSelection(const Candidate &candidate);

    void loadCustomPhrase(std::istream &in);
    void saveCustomPhrase(std::ostream &out, std::string_view currentContent);
    bool pruneExpired();

    std::size_t size() const { return entries_.size(); }
    bool dirty() const { return changed_; }
    int confidenceForText(std::string_view text) const;

private:
    struct Entry {
        Candidate candidate;
        int64_t lastSeen = 0;
        bool persistent = false;
        int preferredOrder = 1;
    };

    static std::string keyFor(std::string_view pinyin,
                              std::string_view text);
    int64_t currentTimestamp() const;
    int64_t nextTimestamp();
    static std::string hexEncode(std::string_view value);
    static std::optional<std::string> hexDecode(std::string_view value);
    static std::optional<Candidate>
    candidateFromWords(
        const std::vector<libime::HistoryBigram::WordWithCode> &words);
    static std::unordered_set<std::string>
    existingPhraseKeys(std::string_view content);
    static std::string removeManagedBlock(std::string_view content);
    void enforceLimit();

    bool changed_ = false;
    int64_t lastTimestamp_ = 0;
    std::size_t maxEntries_ = 500;
    std::unordered_map<std::string, Entry> entries_;
};

std::optional<Candidate>
candidateFromCommit(std::string_view typedPinyin, std::string_view text);
std::optional<std::vector<libime::HistoryBigram::WordWithCode>>
parseCommit(std::string_view typedPinyin, std::string_view text);

} // namespace fcitx::smartphrase

#endif
