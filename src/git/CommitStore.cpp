#include "git/CommitStore.hpp"

#include "util/Encoding.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <iterator>

namespace git_tools {

namespace {

constexpr size_t   kRowPage         = CommitStore::kPageRows;
constexpr size_t   kMaxDateLen      = 255;
constexpr size_t   kMaxSubjectLen   = size_t{512} * 1024;
constexpr uint32_t kTextDate        = 0xFFFFFFFF;
constexpr size_t   kPackedDateLen   = 19;
constexpr char     kPersonSeparator = kFieldSeparator;

template <typename CharT>
int HexValue(CharT c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

template <typename CharT>
size_t DecodeHex(std::basic_string_view<CharT> hex, uint8_t (&out)[32]) {
    if (hex.empty() || hex.size() % 2 != 0 || hex.size() > 2 * sizeof(out)) {
        return 0;
    }
    for (size_t i = 0; i < hex.size(); i += 2) {
        const int hi = HexValue(hex[i]);
        const int lo = HexValue(hex[i + 1]);
        if (hi < 0 || lo < 0) return 0;
        out[i / 2] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return hex.size() / 2;
}

template <typename S>
S EncodeHex(const uint8_t* bytes, size_t digits) {
    static constexpr char kDigits[] = "0123456789abcdef";
    S                     out(digits, '0');
    for (size_t i = 0; i < digits; ++i) {
        const uint8_t b = bytes[i / 2];
        out[i]          = static_cast<typename S::value_type>(
            kDigits[(i % 2 == 0) ? (b >> 4) : (b & 0xF)]);
    }
    return out;
}

void AppendPadded(std::wstring& out, int64_t value, int width) {
    wchar_t digits[20];
    int     n = 0;
    do {
        digits[n++] = static_cast<wchar_t>(L'0' + value % 10);
        value /= 10;
    } while (value > 0 && n < 20);
    out.append(static_cast<size_t>(std::max(width - n, 0)), L'0');
    while (n > 0) out += digits[--n];
}

std::optional<unsigned> DateField(std::string_view s, size_t pos, size_t len) {
    const std::optional<std::uint64_t> value = ParseUnsigned(s.substr(pos, len));
    if (!value) return std::nullopt;
    return static_cast<unsigned>(*value);
}

}

std::optional<uint32_t> PackCommitDate(std::string_view s) {
    using namespace std::chrono;
    if (s.size() != kPackedDateLen || s[4] != '-' || s[7] != '-' || s[10] != ' ' ||
        s[13] != ':' || s[16] != ':') {
        return std::nullopt;
    }
    const auto y = DateField(s, 0, 4), mo = DateField(s, 5, 2), d = DateField(s, 8, 2);
    const auto h = DateField(s, 11, 2), mi = DateField(s, 14, 2),
               se = DateField(s, 17, 2);
    if (!y || !mo || !d || !h || !mi || !se || *h > 23 || *mi > 59 || *se > 59) {
        return std::nullopt;
    }
    const year_month_day ymd{year(static_cast<int>(*y)), month(*mo), day(*d)};
    if (!ymd.ok()) return std::nullopt;
    const seconds total = sys_days(ymd).time_since_epoch() + hours(*h) + minutes(*mi) +
                          seconds(*se);
    if (total.count() < 0 || total.count() >= kTextDate) return std::nullopt;
    return static_cast<uint32_t>(total.count());
}

std::wstring FormatCommitDate(uint32_t packed) {
    using namespace std::chrono;
    const sys_seconds    time{seconds(packed)};
    const sys_days       date = floor<days>(time);
    const year_month_day ymd(date);
    const hh_mm_ss       clock(time - date);
    std::wstring         out;
    out.reserve(kPackedDateLen);
    AppendPadded(out, static_cast<int>(ymd.year()), 4);
    out += L'-';
    AppendPadded(out, static_cast<unsigned>(ymd.month()), 2);
    out += L'-';
    AppendPadded(out, static_cast<unsigned>(ymd.day()), 2);
    out += L' ';
    AppendPadded(out, clock.hours().count(), 2);
    out += L':';
    AppendPadded(out, clock.minutes().count(), 2);
    out += L':';
    AppendPadded(out, clock.seconds().count(), 2);
    return out;
}

std::optional<CommitStore::Parsed> CommitStore::Parse(std::string_view record) {
    const size_t start = record.find_first_not_of("\r\n");
    if (start == std::string_view::npos) return std::nullopt;

    const auto fields = SplitFields<kCommitFields.size()>(record.substr(start),
                                                          kFieldSeparator);
    if (!fields) return std::nullopt;
    const auto& f = *fields;

    Parsed out;
    out.hashLen = DecodeHex(f[0], out.hash);
    if (out.hashLen == 0) return std::nullopt;
    out.abbrev  = f[1];
    out.name    = f[2];
    out.email   = f[3];
    out.date    = f[4].substr(0, kMaxDateLen);
    out.subject = f[5].substr(0, kMaxSubjectLen);
    return out;
}

bool CommitStore::Append(std::string_view record) {
    const std::optional<Parsed> parsed = Parse(record);
    if (!parsed) return false;
    const Parsed& p = *parsed;
    if (hashLen_ == 0) hashLen_ = p.hashLen;
    if (p.hashLen != hashLen_) return false;

    if (pages_.empty() || PageCount(pages_.back()) == kRowPage) {
        if (!pages_.empty()) {
            if (deferSeal_) {
                unsealed_.push_back(pages_.size() - 1);
            } else {
                Seal(pages_.size() - 1);
            }
        }
        Page& fresh = pages_.emplace_back();
        fresh.rows.reserve(kRowPage);
        fresh.hashes.reserve(kRowPage * hashLen_);
    }
    Page& page = pages_.back();
    AddRow(page, p);
    page.hashes.insert(page.hashes.end(), p.hash, p.hash + p.hashLen);
    ++count_;
    return true;
}

Commit CommitStore::At(size_t i) const {
    const Located at   = Locate(i);
    const Page&   page = pages_[at.page];
    Touch(at.page);

    Commit c;
    c.fullSha = Hash(at);
    if (at.slot >= page.rows.size()) {
        c.shortSha = c.fullSha.substr(0, 7);
        c.loading  = page.unloaded && !page.restoreFailed;
        return c;
    }

    const Row&             r      = page.rows[at.slot];
    const std::string_view text   = Text(at);
    const std::string_view person = *people_[r.person];
    const size_t           sep    = person.find(kPersonSeparator);

    c.shortSha    = c.fullSha.substr(0, r.abbrevLen);
    c.author      = Utf8ToWide(person.substr(0, sep));
    c.authorEmail = Utf8ToWide(person.substr(sep + 1));
    c.date        = r.date == kTextDate ? Utf8ToWide(DateText(r, text))
                                        : FormatCommitDate(r.date);
    c.subject     = Utf8ToWide(SubjectText(r, text));
    return c;
}

std::wstring CommitStore::Sha(size_t i) const {
    return Hash(Locate(i));
}

size_t CommitStore::IndexOf(std::wstring_view sha) const {
    uint8_t      target[32];
    const size_t len = DecodeHex(sha, target);
    if (len == 0 || len != hashLen_) return npos;
    size_t index = 0;
    for (const Page& page : pages_) {
        const uint8_t* h     = page.hashes.data();
        const size_t   count = PageCount(page);
        for (size_t slot = 0; slot < count; ++slot, ++index) {
            if (std::memcmp(h + slot * len, target, len) == 0) return index;
        }
    }
    return npos;
}

void CommitStore::SetResidentLimit(size_t pages) {
    residentLimit_ = pages;
    EnforceLimit();
}

bool CommitStore::NeedsRestore(size_t i) const {
    const Page& page = pages_[Locate(i).page];
    return page.unloaded && !page.restoreFailed;
}

std::string CommitStore::Revisions(size_t i) const {
    const Page&  page  = pages_[Locate(i).page];
    const size_t count = PageCount(page);
    std::string  out;
    out.reserve(count * (hashLen_ * 2 + 1));
    for (size_t slot = 0; slot < count; ++slot) {
        out += EncodeHex<std::string>(page.hashes.data() + slot * hashLen_, hashLen_ * 2);
        out += '\n';
    }
    return out;
}

bool CommitStore::Restore(size_t i, std::string_view output) {
    const size_t index = Locate(i).page;
    Page&        page  = pages_[index];
    if (!page.unloaded) return true;

    const size_t expected = PageCount(page);
    Page         fresh;
    fresh.rows.reserve(expected);
    bool   ok    = true;
    size_t start = 0;
    while (ok && start <= output.size()) {
        const size_t nul = output.find('\0', start);
        const size_t end = (nul == std::string_view::npos) ? output.size() : nul;
        const std::string_view record = output.substr(start, end - start);
        start                         = end + 1;

        const std::optional<Parsed> parsed = Parse(record);
        if (!parsed) continue;
        const Parsed& p    = *parsed;
        const size_t  slot = fresh.rows.size();
        ok                 = slot < expected && p.hashLen == hashLen_ &&
             std::memcmp(p.hash, page.hashes.data() + slot * hashLen_, hashLen_) == 0;
        if (ok) AddRow(fresh, p);
    }
    if (!ok || fresh.rows.size() != expected) {
        page.restoreFailed = true;
        return false;
    }

    page.rows     = std::move(fresh.rows);
    page.text     = std::move(fresh.text);
    page.unloaded = false;
    Seal(index);
    return true;
}

void CommitStore::AddRow(Page& page, const Parsed& p) {
    Row r{};
    r.text      = static_cast<uint32_t>(page.text.size());
    r.person    = Intern(p.name, p.email);
    r.abbrevLen = static_cast<uint8_t>(std::min(p.abbrev.size(), p.hashLen * 2));
    if (const std::optional<uint32_t> packed = PackCommitDate(p.date)) {
        r.date = *packed;
    } else {
        r.date    = kTextDate;
        r.dateLen = static_cast<uint8_t>(p.date.size());
        page.text.append(p.date);
    }
    page.text.append(p.subject);
    page.rows.push_back(r);
}

std::optional<CommitStore::SealJob> CommitStore::NextSeal() const {
    if (unsealed_.empty()) return std::nullopt;
    const size_t index = unsealed_.front();
    return SealJob{index, pages_[index].text};
}

void CommitStore::FinishSeal(size_t page, std::optional<std::string> packed) {
    std::erase(unsealed_, page);
    Install(page, std::move(packed));
}

void CommitStore::Seal(size_t index) {
    Install(index, codec_.Pack(pages_[index].text));
}

void CommitStore::Install(size_t index, std::optional<std::string> packed) {
    Page& page  = pages_[index];
    page.sealed = true;
    if (packed) {
        page.packed  = std::move(*packed);
        page.rawSize = static_cast<uint32_t>(page.text.size());
        std::string().swap(page.text);
    } else {
        page.text.shrink_to_fit();
    }
    Forget(index);
    Touch(index);
    EnforceLimit();
}

void CommitStore::Unload(size_t index) {
    Page& page = pages_[index];
    std::vector<Row>().swap(page.rows);
    std::string().swap(page.text);
    std::string().swap(page.packed);
    page.rawSize       = 0;
    page.unloaded      = true;
    page.restoreFailed = false;
    Forget(index);
}

void CommitStore::EnforceLimit() {
    if (residentLimit_ == 0) return;
    for (;;) {
        size_t resident = 0;
        size_t oldest   = npos;
        for (size_t i = 0; i < pages_.size(); ++i) {
            const Page& page = pages_[i];
            if (!page.sealed || page.unloaded) continue;
            ++resident;
            if (oldest == npos || page.lastUse < pages_[oldest].lastUse) {
                oldest = i;
            }
        }
        if (resident <= residentLimit_) return;
        Unload(oldest);
    }
}

void CommitStore::Forget(size_t index) const {
    for (CachedPage& cached : cache_) {
        if (cached.page == index) {
            cached.page = npos;
            std::string().swap(cached.text);
        }
    }
}

void CommitStore::Touch(size_t index) const {
    pages_[index].lastUse = ++tick_;
}

size_t CommitStore::PageCount(const Page& page) const {
    return hashLen_ ? page.hashes.size() / hashLen_ : 0;
}

CommitStore::Located CommitStore::Locate(size_t i) const {
    return {i / kRowPage, i % kRowPage};
}

std::string_view CommitStore::PageText(size_t index) const {
    const Page& page = pages_[index];
    if (page.packed.empty()) return page.text;
    for (const CachedPage& cached : cache_) {
        if (cached.page == index) return cached.text;
    }
    CachedPage& slot = cache_[cacheNext_];
    cacheNext_       = (cacheNext_ + 1) % std::size(cache_);
    slot.page        = index;
    slot.text        = codec_.Unpack(page.packed, page.rawSize).value_or(std::string());
    return slot.text;
}

std::string_view CommitStore::Text(const Located& at) const {
    const std::vector<Row>& rows = pages_[at.page].rows;
    if (at.slot >= rows.size()) return {};
    const std::string_view all   = PageText(at.page);
    const size_t           begin = rows[at.slot].text;
    const size_t end = (at.slot + 1 < rows.size()) ? rows[at.slot + 1].text : all.size();
    if (begin > end || end > all.size()) return {};
    return all.substr(begin, end - begin);
}

std::wstring CommitStore::Hash(const Located& at) const {
    return EncodeHex<std::wstring>(pages_[at.page].hashes.data() + at.slot * hashLen_,
                                   hashLen_ * 2);
}

std::string_view CommitStore::DateText(const Row& r, std::string_view text) {
    const size_t len = r.date == kTextDate ? r.dateLen : 0;
    return text.substr(0, std::min(len, text.size()));
}

std::string_view CommitStore::SubjectText(const Row& r, std::string_view text) {
    return text.substr(DateText(r, text).size());
}

uint32_t CommitStore::Intern(std::string_view name, std::string_view email) {
    std::string key;
    key.reserve(name.size() + 1 + email.size());
    key.append(name);
    key += kPersonSeparator;
    key.append(email);
    auto [it, inserted] = personIndex_.try_emplace(std::move(key),
                                                   static_cast<uint32_t>(people_.size()));
    if (inserted) people_.push_back(&it->first);
    return it->second;
}

}
