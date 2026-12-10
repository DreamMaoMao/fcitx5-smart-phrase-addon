/*
 * SPDX-FileCopyrightText: 2026 fcitx5-smart-phrase-addon contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "smartphrase.h"
#include <algorithm>
#include <chrono>
#include <limits>
#include <ranges>
#include <sstream>
#include <fcitx-utils/utf8.h>
#include <libime/pinyin/pinyinencoder.h>

namespace fcitx::smartphrase {

namespace {

constexpr int correctionEvidence = 3;
constexpr int wholeCommitEvidence = 5;
constexpr int splitPenalty = 4;
constexpr int promotionThreshold = 6;
constexpr int64_t expirationMilliseconds =
    30LL * 24 * 60 * 60 * 1000;
constexpr std::string_view managedBegin = "# BEGIN fcitx5-smart-phrase";
constexpr std::string_view managedEnd = "# END fcitx5-smart-phrase";

bool isCjk(uint32_t chr) {
    return (chr >= 0x3400 && chr <= 0x4dbf) ||
           (chr >= 0x4e00 && chr <= 0x9fff) ||
           (chr >= 0xf900 && chr <= 0xfaff) ||
           (chr >= 0x20000 && chr <= 0x2fa1f);
}

} // namespace

std::optional<std::vector<Unit>>
Session::splitWords(const std::vector<libime::HistoryBigram::WordWithCode>
                        &words) {
    std::vector<Unit> units;
    for (const auto &[word, encodedPinyin] : words) {
        if (word.empty() || encodedPinyin.empty() ||
            encodedPinyin.size() % 2 != 0) {
            return std::nullopt;
        }
        const auto count = utf8::lengthValidated(word);
        if (count == utf8::INVALID_LENGTH || encodedPinyin.size() != count * 2) {
            return std::nullopt;
        }

        const auto range = utf8::MakeUTF8CharRange(word);
        size_t index = 0;
        for (auto iter = range.begin(); iter != range.end(); ++iter, ++index) {
            if (!isCjk(utf8::getChar(iter.view()))) {
                return std::nullopt;
            }
            units.push_back(
                {std::string(iter.view()), encodedPinyin.substr(index * 2, 2)});
        }
    }
    return units;
}

std::optional<Candidate>
Session::makeCandidate(const std::vector<Unit> &units) {
    if (units.size() != 2) {
        return std::nullopt;
    }

    Candidate candidate;
    for (const auto &[word, encodedPinyin] : units) {
        if (word.empty() || encodedPinyin.size() != 2) {
            return std::nullopt;
        }
        const auto initial = static_cast<libime::PinyinInitial>(
            static_cast<unsigned char>(encodedPinyin[0]));
        const auto final = static_cast<libime::PinyinFinal>(
            static_cast<unsigned char>(encodedPinyin[1]));
        if (!libime::PinyinEncoder::isValidInitialFinal(initial, final)) {
            return std::nullopt;
        }
        candidate.text += word;
        candidate.encodedPinyin += encodedPinyin;
        candidate.pinyin += libime::PinyinEncoder::initialFinalToPinyinString(
            initial, final);
    }
    return candidate;
}

void Session::trim() {
    constexpr size_t maxUnits = 8;
    if (units_.size() <= maxUnits) {
        return;
    }
    const size_t remove = units_.size() - maxUnits;
    units_.erase(units_.begin(), units_.begin() + remove);
    cursor_ = cursor_ > remove ? cursor_ - remove : 0;
}

std::optional<Observation>
Session::currentCandidate(ObservationType type) const {
    if (!corrected_ || units_.size() < 2) {
        if (type != ObservationType::Split || units_.size() != 2) {
            return std::nullopt;
        }
    }
    size_t start = 0;
    if (cursor_ >= 2) {
        start = cursor_ - 2;
    }
    if (start + 2 > units_.size()) {
        return std::nullopt;
    }
    auto candidate = makeCandidate({units_[start], units_[start + 1]});
    if (!candidate) {
        return std::nullopt;
    }
    return Observation{std::move(*candidate), type};
}

std::optional<Observation>
Session::observeCommit(const std::vector<libime::HistoryBigram::WordWithCode>
                           &selectedWords) {
    auto inserted = splitWords(selectedWords);
    if (!inserted || inserted->empty()) {
        end();
        return std::nullopt;
    }

    const bool wasCorrected = corrected_;
    const size_t oldSize = units_.size();
    units_.insert(units_.begin() + cursor_, inserted->begin(),
                  inserted->end());
    cursor_ += inserted->size();
    trim();
    if (wasCorrected && inserted->size() == 1) {
        return currentCandidate(ObservationType::Correction);
    }
    if (oldSize == 1 && inserted->size() == 1 && units_.size() == 2 &&
        cursor_ == units_.size()) {
        return currentCandidate(ObservationType::Split);
    }
    return std::nullopt;
}

std::optional<Observation> Session::observeClientBackspace() {
    if (cursor_ == 0) {
        return std::nullopt;
    }
    units_.erase(units_.begin() + cursor_ - 1);
    --cursor_;
    corrected_ = true;
    return currentCandidate(ObservationType::Correction);
}

std::optional<Observation> Session::observeClientDelete() {
    if (cursor_ >= units_.size()) {
        return std::nullopt;
    }
    units_.erase(units_.begin() + cursor_);
    corrected_ = true;
    return currentCandidate(ObservationType::Correction);
}

void Session::moveCursorLeft() {
    if (cursor_ > 0) {
        --cursor_;
    }
}

void Session::moveCursorRight() {
    if (cursor_ < units_.size()) {
        ++cursor_;
    }
}

void Session::moveCursorHome() { cursor_ = 0; }

void Session::moveCursorEnd() { cursor_ = units_.size(); }

void Session::end() {
    units_.clear();
    cursor_ = 0;
    corrected_ = false;
}

std::optional<std::vector<libime::HistoryBigram::WordWithCode>>
parseCommit(std::string_view typedPinyin, std::string_view text) {
    if (typedPinyin.empty() || text.empty()) {
        return std::nullopt;
    }

    std::string normalized(typedPinyin);
    std::vector<char> encoded;
    try {
        encoded = libime::PinyinEncoder::encodeOneUserPinyin(normalized);
    } catch (const std::exception &) {
        return std::nullopt;
    }

    const auto count = utf8::lengthValidated(text);
    if (count == utf8::INVALID_LENGTH || count == 0 || count > 4 ||
        encoded.size() != count * 2) {
        return std::nullopt;
    }

    std::vector<libime::HistoryBigram::WordWithCode> words;
    const auto range = utf8::MakeUTF8CharRange(text);
    size_t index = 0;
    for (auto iter = range.begin(); iter != range.end(); ++iter, ++index) {
        if (!isCjk(utf8::getChar(iter.view()))) {
            return std::nullopt;
        }
        words.emplace_back(
            std::string(iter.view()),
            std::string(encoded.data() + index * 2, 2));
    }
    return words;
}

std::optional<Candidate>
candidateFromCommit(std::string_view typedPinyin, std::string_view text) {
    auto words = parseCommit(typedPinyin, text);
    if (!words || words->size() != 2) {
        return std::nullopt;
    }
    auto units = Session::splitWords(*words);
    if (!units) {
        return std::nullopt;
    }
    return Session::makeCandidate(*units);
}

std::string Store::keyFor(std::string_view pinyin, std::string_view text) {
    std::string key(pinyin);
    key.push_back('\x1f');
    key += text;
    return key;
}

int64_t Store::currentTimestamp() const {
    const auto timestamp =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count();
    return std::max(lastTimestamp_, timestamp);
}

int64_t Store::nextTimestamp() {
    const auto timestamp = currentTimestamp();
    lastTimestamp_ = std::max(lastTimestamp_ + 1, timestamp);
    return lastTimestamp_;
}

std::string Store::hexEncode(std::string_view value) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(value.size() * 2);
    for (const unsigned char c : value) {
        result.push_back(digits[c >> 4]);
        result.push_back(digits[c & 0x0f]);
    }
    return result;
}

std::optional<std::string> Store::hexDecode(std::string_view value) {
    if (value.size() % 2 != 0) {
        return std::nullopt;
    }
    auto digit = [](char c) -> int {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f') {
            return c - 'a' + 10;
        }
        if (c >= 'A' && c <= 'F') {
            return c - 'A' + 10;
        }
        return -1;
    };
    std::string result;
    result.reserve(value.size() / 2);
    for (size_t i = 0; i < value.size(); i += 2) {
        const int high = digit(value[i]);
        const int low = digit(value[i + 1]);
        if (high < 0 || low < 0) {
            return std::nullopt;
        }
        result.push_back(static_cast<char>((high << 4) | low));
    }
    return result;
}

bool Store::observeCorrection(const Candidate &candidate) {
    auto &entry = entries_[keyFor(candidate.pinyin, candidate.text)];
    if (entry.lastSeen == 0) {
        entry.candidate = candidate;
    }
    entry.candidate.confidence += correctionEvidence;
    entry.lastSeen = nextTimestamp();
    entry.persistent =
        entry.persistent ||
        entry.candidate.confidence >= promotionThreshold;
    enforceLimit();
    changed_ = true;
    return entry.candidate.confidence >= promotionThreshold;
}

std::optional<Candidate>
Store::candidateFromWords(
    const std::vector<libime::HistoryBigram::WordWithCode> &words) {
    auto units = Session::splitWords(words);
    if (!units || units->size() != 2) {
        return std::nullopt;
    }
    return Session::makeCandidate(*units);
}

bool Store::observeWholeCommit(
    const std::vector<libime::HistoryBigram::WordWithCode> &words) {
    auto candidate = candidateFromWords(words);
    if (!candidate) {
        return false;
    }
    auto iter = entries_.find(keyFor(candidate->pinyin, candidate->text));
    if (iter == entries_.end()) {
        return false;
    }
    iter->second.candidate.confidence += wholeCommitEvidence;
    iter->second.lastSeen = nextTimestamp();
    iter->second.persistent =
        iter->second.persistent ||
        iter->second.candidate.confidence >= promotionThreshold;
    enforceLimit();
    changed_ = true;
    return true;
}

bool Store::observeSplitCommit(const Candidate &candidate) {
    auto iter = entries_.find(keyFor(candidate.pinyin, candidate.text));
    if (iter == entries_.end()) {
        return false;
    }
    iter->second.candidate.confidence -= splitPenalty;
    if (iter->second.persistent) {
        iter->second.candidate.confidence =
            std::max(1, iter->second.candidate.confidence);
    } else if (iter->second.candidate.confidence <= 0) {
        entries_.erase(iter);
    }
    enforceLimit();
    changed_ = true;
    return true;
}

bool Store::observeSelection(const Candidate &selected) {
    std::string normalized(selected.pinyin);
    std::erase(normalized, '\'');

    bool hasPinyin = false;
    for (const auto &[_, entry] : entries_) {
        if (entry.candidate.pinyin == normalized) {
            hasPinyin = true;
            break;
        }
    }
    if (!hasPinyin) {
        return false;
    }

    bool changed = false;
    Candidate promoted = selected;
    promoted.pinyin = normalized;
    promoted.confidence = std::max(promoted.confidence, promotionThreshold);
    const auto key = keyFor(normalized, promoted.text);
    if (!entries_.contains(key)) {
        entries_.emplace(
            key, Entry{std::move(promoted), nextTimestamp(), true, 1});
        changed = true;
    }

    for (auto &[_, entry] : entries_) {
        if (entry.candidate.pinyin != normalized) {
            continue;
        }
        const int order = entry.candidate.text == selected.text ? 1 : 2;
        if (entry.preferredOrder != order) {
            entry.preferredOrder = order;
            changed = true;
        }
    }
    changed_ = changed_ || changed;
    return changed;
}

int Store::confidenceForText(std::string_view text) const {
    for (const auto &[_, entry] : entries_) {
        if (entry.candidate.text == text) {
            return entry.candidate.confidence;
        }
    }
    return 0;
}

void Store::enforceLimit() {
    bool changed = false;
    while (entries_.size() > maxEntries_) {
        auto oldest = std::min_element(
            entries_.begin(), entries_.end(), [](const auto &lhs,
                                                const auto &rhs) {
                if (lhs.second.lastSeen != rhs.second.lastSeen) {
                    return lhs.second.lastSeen < rhs.second.lastSeen;
                }
                return lhs.second.candidate.confidence <
                       rhs.second.candidate.confidence;
            });
        if (oldest == entries_.end()) {
            break;
        }
        entries_.erase(oldest);
        changed = true;
    }
    changed_ = changed_ || changed;
}

void Store::setMaxEntries(std::size_t maxEntries) {
    maxEntries_ = std::max<std::size_t>(1, maxEntries);
    enforceLimit();
}

bool Store::pruneExpired() {
    const auto currentTime = currentTimestamp();
    const auto oldSize = entries_.size();
    std::erase_if(entries_, [currentTime](const auto &item) {
        return currentTime - item.second.lastSeen > expirationMilliseconds;
    });
    const bool changed = entries_.size() != oldSize;
    changed_ = changed_ || changed;
    return changed;
}

std::unordered_set<std::string>
Store::existingPhraseKeys(std::string_view content) {
    std::unordered_set<std::string> keys;
    std::istringstream in{std::string(content)};
    std::string line;
    bool managed = false;
    while (std::getline(in, line)) {
        if (line.starts_with(managedBegin)) {
            managed = true;
            continue;
        }
        if (line.starts_with(managedEnd)) {
            managed = false;
            continue;
        }
        if (managed || line.empty() || line.starts_with('#') ||
            line.starts_with(';')) {
            continue;
        }
        const auto comma = line.find(',');
        const auto equal = line.find('=', comma);
        if (comma == std::string::npos || equal == std::string::npos) {
            continue;
        }
        keys.insert(keyFor(line.substr(0, comma),
                           line.substr(equal + 1)));
    }
    return keys;
}

void Store::loadCustomPhrase(std::istream &in) {
    entries_.clear();
    std::string line;
    bool managed = false;
    while (std::getline(in, line)) {
        if (line.starts_with(managedBegin)) {
            managed = true;
            continue;
        }
        if (line.starts_with(managedEnd)) {
            managed = false;
            continue;
        }
        if (!managed || !line.starts_with("# smart ")) {
            continue;
        }

        std::istringstream row(line.substr(8));
        std::vector<std::string> fields;
        std::string field;
        while (row >> field) {
            fields.push_back(std::move(field));
        }
        if (fields.size() < 4) {
            continue;
        }
        auto parseValue = [](std::string_view field) {
            const auto equal = field.find('=');
            if (equal == std::string_view::npos) {
                return std::string{};
            }
            return std::string(field.substr(equal + 1));
        };
        int confidence = 0;
        int64_t seen = 0;
        try {
            confidence = std::stoi(parseValue(fields[0]));
            seen = std::stoll(parseValue(fields[1]));
        } catch (const std::exception &) {
            continue;
        }
        int order = 1;
        std::string textValue;
        std::string pinyinValue;
        for (const auto &item : fields | std::views::drop(2)) {
            if (item.starts_with("order=")) {
                try {
                    order = std::clamp(std::stoi(parseValue(item)), 1, 2);
                } catch (const std::exception &) {
                    order = 1;
                }
            } else if (item.starts_with("text=")) {
                textValue = parseValue(item);
            } else if (item.starts_with("pinyin=")) {
                pinyinValue = parseValue(item);
            }
        }
        auto text = hexDecode(textValue);
        auto pinyin = hexDecode(pinyinValue);
        if (!text || !pinyin || confidence < promotionThreshold) {
            continue;
        }
        Candidate candidate{*text, *pinyin, {}, confidence};
        auto key = keyFor(candidate.pinyin, candidate.text);
        entries_[std::move(key)] =
            Entry{std::move(candidate), seen, true, order};
    }
    enforceLimit();
}

std::string Store::removeManagedBlock(std::string_view content) {
    std::istringstream in{std::string(content)};
    std::ostringstream out;
    std::string line;
    bool managed = false;
    while (std::getline(in, line)) {
        if (line.starts_with(managedBegin)) {
            managed = true;
            continue;
        }
        if (line.starts_with(managedEnd)) {
            managed = false;
            continue;
        }
        if (!managed) {
            out << line << '\n';
        }
    }
    return out.str();
}

void Store::saveCustomPhrase(std::ostream &out,
                             std::string_view currentContent) {
    Store persisted;
    persisted.maxEntries_ = maxEntries_;
    std::istringstream persistedInput{std::string(currentContent)};
    persisted.loadCustomPhrase(persistedInput);
    for (const auto &[key, entry] : persisted.entries_) {
        entries_.try_emplace(key, entry);
    }
    enforceLimit();

    auto base = removeManagedBlock(currentContent);
    auto existing = existingPhraseKeys(base);

    std::vector<const Entry *> entries;
    entries.reserve(entries_.size());
    for (const auto &[_, entry] : entries_) {
        if (!entry.persistent) {
            continue;
        }
        if (existing.contains(
                keyFor(entry.candidate.pinyin, entry.candidate.text))) {
            continue;
        }
        entries.push_back(&entry);
    }
    std::sort(entries.begin(), entries.end(), [](const Entry *lhs,
                                                 const Entry *rhs) {
        if (lhs->candidate.pinyin != rhs->candidate.pinyin) {
            return lhs->candidate.pinyin < rhs->candidate.pinyin;
        }
        if (lhs->preferredOrder != rhs->preferredOrder) {
            return lhs->preferredOrder < rhs->preferredOrder;
        }
        if (lhs->candidate.confidence != rhs->candidate.confidence) {
            return lhs->candidate.confidence > rhs->candidate.confidence;
        }
        if (lhs->lastSeen != rhs->lastSeen) {
            return lhs->lastSeen > rhs->lastSeen;
        }
        return lhs->candidate.text < rhs->candidate.text;
    });

    out << base;
    if (!entries.empty()) {
        out << managedBegin << '\n';
        for (const auto *entry : entries) {
            out << "# smart confidence=" << entry->candidate.confidence
                << " seen=" << entry->lastSeen
                << " order=" << entry->preferredOrder
                << " text=" << hexEncode(entry->candidate.text)
                << " pinyin=" << hexEncode(entry->candidate.pinyin) << '\n';
            out << entry->candidate.pinyin << ',' << entry->preferredOrder
                << '='
                << entry->candidate.text << '\n';
        }
        out << managedEnd << '\n';
    }
    changed_ = false;
}

} // namespace fcitx::smartphrase
