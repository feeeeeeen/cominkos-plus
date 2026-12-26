// diag_test.exe WORKDIR: the diagnostic records' parts without ESP-IDF
// (main/app/diag_core, main/app/diag_ring; docs/storage-ja.md):
//   D1: the buckets, the counts and their file (added up, sections, a broken
//       file started again, the .tmp read when the file is missing), a failed
//       power-up's line, the size limit and its one generation;
//   D2: the ring (oldest lines go, long lines cut), which lines start a record
//       (levels, the quiet list), the same line again, records too close, the
//       lines before and after, a record closed by time or forced.
//
// The ESP-IDF sides (the log hook, the card, the times) are not built here.

#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <direct.h>

#include "diag_core.h"
#include "diag_ring.h"

namespace {

int g_failures = 0;

void Check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

std::string Slurp(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

bool Exists(const std::string& path) {
    return std::ifstream(path).good();
}

long SizeOf(const std::string& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    return in.good() ? static_cast<long>(in.tellg()) : -1;
}

void Buckets() {
    using namespace diag;
    Check(BucketFor(true, true, 50) == kBucketBoot, "bucket: boot first");
    Check(BucketFor(false, true, 50) == kBucketWake, "bucket: wake");
    Check(std::strcmp(BucketLabel(BucketFor(false, false, 99)), "<100") == 0, "bucket: 99 ms is <100");
    Check(std::strcmp(BucketLabel(BucketFor(false, false, 100)), "100-149") == 0, "bucket: 100 ms is 100-149");
    Check(std::strcmp(BucketLabel(BucketFor(false, false, 210)), "200-249") == 0, "bucket: 210 ms is 200-249");
    Check(std::strcmp(BucketLabel(BucketFor(false, false, 4999)), "2000-4999") == 0, "bucket: 4999 ms");
    Check(std::strcmp(BucketLabel(BucketFor(false, false, 5000)), "5000-") == 0, "bucket: 5000 ms is the last");
    Check(std::strcmp(BucketLabel(BucketFor(false, false, 100000000)), "5000-") == 0, "bucket: long off");
    bool labels = true;
    for (int i = 0; i < kBucketCount; ++i) labels = labels && BucketOfLabel(BucketLabel(i)) == i;
    Check(labels && BucketOfLabel("nope") == -1, "bucket: every label read back");
}

void Counts(const std::string& work) {
    using namespace diag;
    Table t;
    Check(t.Empty(), "table: empty at first");
    t.Add(BucketFor(false, false, 210), 1, 104);
    t.Add(BucketFor(false, false, 210), 2, 421);
    t.Add(BucketFor(false, false, 230), 4, 900);
    t.Add(kBucketBoot, 1, 110);
    const Cell& c = t.cells[BucketFor(false, false, 210)];
    Check(c.ok == 1 && c.failed == 2 && c.retries == 4 && c.ms_sum == 1425 && c.ms_max == 900,
          "table: ok, failed, retries, ms in a bucket");
    Check(t.Count() == 4 && t.Failed() == 2, "table: totals");

    std::vector<Section> sections;
    AddToSections(&sections, "fw a", t);
    AddToSections(&sections, "fw a", t);
    Check(sections.size() == 1 && sections[0].table.Count() == 8, "sections: same build added up");
    const std::string text = FormatCounts(sections);
    std::vector<Section> back;
    Check(ParseCounts(text, &back) && back.size() == 1 && back[0].name == "fw a", "counts: file read back");
    bool same = true;
    for (int i = 0; i < kBucketCount; ++i) {
        const Cell& a = sections[0].table.cells[i];
        const Cell& b = back[0].table.cells[i];
        same = same && a.ok == b.ok && a.failed == b.failed && a.retries == b.retries && a.ms_sum == b.ms_sum &&
               a.ms_max == b.ms_max;
    }
    Check(same, "counts: every cell the same after the round trip");
    Check(text.find("200-249") != std::string::npos && text.find("66.7") != std::string::npos,
          "counts: the row and its fail% (2 of 3 = 66.7)");
    std::printf("---- counts file ----\n%s---------------------\n", text.c_str());

    // CRLF (edited in Notepad) still reads.
    std::string crlf;
    for (char ch : text) {
        if (ch == '\n') crlf += '\r';
        crlf += ch;
    }
    Check(ParseCounts(crlf, &back) && back.size() == 1, "counts: CRLF lines read");
    // Broken files.
    Check(!ParseCounts(text.substr(0, text.size() / 2), &back), "counts: no end mark = broken");
    std::string bad = text;
    bad.replace(bad.find("200-249") + 10, 1, "x");
    Check(!ParseCounts(bad, &back), "counts: a broken number = broken");
    Check(!ParseCounts(text + "more\n", &back), "counts: lines after the end mark = broken");
    Check(!ParseCounts("200-249 1 2 3 4 5 6 7\n# end\n", &back), "counts: a row outside a section = broken");
    Check(ParseCounts("# end\n", &back) && back.empty(), "counts: an empty file with its end mark");

    // Sections: the oldest dropped.
    std::vector<Section> many;
    for (int i = 0; i < kMaxSections + 3; ++i) AddToSections(&many, "fw " + std::to_string(i), t);
    Check(static_cast<int>(many.size()) == kMaxSections && many.front().name == "fw 3" &&
              many.back().name == "fw " + std::to_string(kMaxSections + 2),
          "sections: the newest kept");

    // The file: added up over two merges, a new build its own section.
    const std::string path = work + "/poweron_counts.txt";
    std::remove(path.c_str());
    std::remove((path + ".tmp").c_str());
    bool restarted = true;
    Check(MergeCountsFile(path, "fw a", t, &restarted) && !restarted, "file: made");
    Check(MergeCountsFile(path, "fw a", t, &restarted) && !restarted, "file: added to");
    Check(MergeCountsFile(path, "fw b", t, &restarted), "file: another build");
    Check(ParseCounts(Slurp(path), &back) && back.size() == 2 && back[0].table.Count() == 8 &&
              back[1].table.Count() == 4,
          "file: two sections, 8 and 4 power-ups");
    Check(!Exists(path + ".tmp"), "file: no .tmp left");
    // Cut short after the remove: the .tmp is read.
    std::rename(path.c_str(), (path + ".tmp").c_str());
    Check(MergeCountsFile(path, "fw b", t, &restarted) && !restarted, "file: read from the .tmp");
    Check(ParseCounts(Slurp(path), &back) && back.size() == 2 && back[1].table.Count() == 8,
          "file: the .tmp's counts kept");
    // A broken file: started again.
    {
        std::ofstream(path, std::ios::binary) << "garbage\n";
    }
    Check(MergeCountsFile(path, "fw c", t, &restarted) && restarted, "file: broken, started again");
    Check(ParseCounts(Slurp(path), &back) && back.size() == 1 && back[0].name == "fw c", "file: only the new counts");
}

void Names() {
    using namespace diag;
    Check(FirmwareName("0.0.1", "Nov 22 2026", "19:19:45", "3f9a1c2be0d4") == "0.0.1 Nov 22 2026 19:19:45 elf 3f9a1c2b",
          "name: version, build time and the ELF's SHA256 (8 digits)");
    Check(FirmwareName("0.0.1", "Nov 22 2026", "19:19:45", "3f9a1c2be0d4") !=
              FirmwareName("0.0.1", "Nov 22 2026", "19:19:45", "77aa1c2be0d4"),
          "name: another build, another name");
    Check(FirmwareName("v", "d", "t", "") == "v d t elf ?", "name: no SHA");
    FailRecord r;
    r.fw = FirmwareName("0.0.1", "Nov 22 2026", "19:19:45", "3f9a1c2b");
    Record rec;
    Check(FormatFailRecord(r).find(" fw=0.0.1_Nov_22_2026_19:19:45_elf_3f9a1c2b\n") != std::string::npos &&
              FormatRecordHeader("", 0, r.fw, rec, 0).find(" fw=0.0.1_Nov_22_2026_19:19:45_elf_3f9a1c2b ") !=
                  std::string::npos,
          "name: the same in the failure line and the log record");
}

void FailLine() {
    using namespace diag;
    FailRecord r;
    r.time = "2026-11-30 21:05:12";
    r.uptime_ms = 1234567;
    r.fw = "268cd02 Nov 30 2026 12:00:00";
    r.bucket = BucketFor(false, false, 212);
    r.off_ms = 212;
    r.on_before_ms = 812;
    r.since_update_ms = 212;
    r.source = Source::Touch;
    r.screen = "book page";
    r.tries = 2;
    r.ms = 421;
    r.failed_at = "pwrgood";
    r.regs = true;
    r.p0 = 0x27;
    r.revid = 0x65;
    r.enable = 0x20;
    r.battery_mv = 3987;
    r.battery_ma = -120;
    const std::string line = FormatFailRecord(r);
    std::printf("---- fail line ----\n%s-------------------\n", line.c_str());
    Check(line.compare(0, 19, "2026-11-30 21:05:12") == 0 && line.back() == '\n' &&
              line.find('\n') == line.size() - 1,
          "fail: one line, the time first");
    Check(line.find(" up=1234.5s") != std::string::npos && line.find(" off=200-249") != std::string::npos &&
              line.find(" off_ms=212") != std::string::npos && line.find(" from=touch") != std::string::npos &&
              line.find(" screen=book_page") != std::string::npos && line.find(" tries=2 ms=421") != std::string::npos &&
              line.find(" failed_at=pwrgood") != std::string::npos && line.find(" p0=0x27") != std::string::npos &&
              line.find(" enable=0x20") != std::string::npos && line.find(" battery_mv=3987 battery_ma=-120") != std::string::npos &&
              line.find(" fw=268cd02_Nov_30_2026_12:00:00") != std::string::npos,
          "fail: the fields");
    FailRecord blank;
    const std::string b = FormatFailRecord(blank);
    Check(b.compare(0, 13, "clock-not-set") == 0 && b.find(" off_ms=-") != std::string::npos &&
              b.find(" p0=") == std::string::npos && b.find("battery") == std::string::npos,
          "fail: no clock, no registers, no battery");
}

void Limits(const std::string& work) {
    using namespace diag;
    const std::string path = work + "/log.txt";
    std::remove(path.c_str());
    std::remove((path + ".1").c_str());
    const std::string chunk(100, 'a');
    for (int i = 0; i < 9; ++i) AppendLimited(path, chunk + "\n", 1000);
    Check(SizeOf(path) == 909 && !Exists(path + ".1"), "limit: under it, appended");
    AppendLimited(path, chunk + "\n", 1000);
    Check(SizeOf(path) == 101 && SizeOf(path + ".1") == 909, "limit: passed, the file moved to .1");
    for (int i = 0; i < 9; ++i) AppendLimited(path, "b\n", 1000);
    AppendLimited(path, chunk + chunk + chunk + chunk + chunk + chunk + chunk + chunk + chunk + "\n", 1000);
    Check(SizeOf(path) == 901 && SizeOf(path + ".1") == 119, "limit: one generation only (the older .1 gone)");
    // A text bigger than the limit on its own: written all the same.
    std::remove(path.c_str());
    std::remove((path + ".1").c_str());
    AppendLimited(path, std::string(2000, 'c'), 1000);
    Check(SizeOf(path) == 2000 && !Exists(path + ".1"), "limit: a new file takes a large text");
}

// ---- D2 ----

struct Ring {
    std::vector<char> text = std::vector<char>(static_cast<size_t>(diag::kRingLines) * diag::kLineBytes);
    std::vector<uint32_t> seqs = std::vector<uint32_t>(diag::kRingLines);
    diag::LogRing ring;
    diag::Trigger trigger;
    Ring() { ring.Init(text.data(), seqs.data(), diag::kRingLines); }
    // As the hook does; true when the line started a record.
    bool Log(const std::string& line, uint32_t now_ms) {
        const diag::LineInfo info = diag::Classify(line.c_str(), static_cast<int>(line.size()));
        const uint32_t seq = ring.Push(line.c_str(), static_cast<int>(line.size()));
        return trigger.OnLine(seq, info, now_ms);
    }
};

void RingLines() {
    using namespace diag;
    Ring r;
    char out[kLineBytes];
    Check(!r.ring.Read(1, out) && r.ring.Newest() == 0, "ring: empty");
    r.ring.Push("I (1) a: one\n", 13);
    Check(r.ring.Read(1, out) && std::strcmp(out, "I (1) a: one") == 0, "ring: a line, its newline dropped");
    r.ring.Push("I (2) a: two\r\n", 14);
    Check(r.ring.Read(2, out) && std::strcmp(out, "I (2) a: two") == 0, "ring: CRLF dropped");
    const std::string longline(500, 'x');
    r.ring.Push(longline.c_str(), static_cast<int>(longline.size()));
    Check(r.ring.Read(3, out) && std::strlen(out) == static_cast<size_t>(kLineBytes - 1), "ring: a long line cut");
    // A Japanese line cut at a character's start: "あ" is 3 bytes.
    std::string jp = "I (3) a: ";
    while (jp.size() < 400) jp += "\xE3\x81\x82";
    r.ring.Push(jp.c_str(), static_cast<int>(jp.size()));
    Check(r.ring.Read(4, out) && (std::strlen(out) - 9) % 3 == 0 && std::strlen(out) >= static_cast<size_t>(kLineBytes - 3),
          "ring: a UTF-8 line cut between characters");
    // A line its writer cut to kLineBytes - 1 inside a character: it ends at the last whole one.
    auto cut = [&](const std::string& tail) {
        std::string line = "W (5) a: " + std::string(kLineBytes - 1 - 9 - tail.size(), 'x') + tail;
        const uint32_t seq = r.ring.Push(line.c_str(), static_cast<int>(line.size()));
        r.ring.Read(seq, out);
        return std::string(out);
    };
    const std::string body = "W (5) a: " + std::string(kLineBytes - 1 - 9, 'x');
    Check(static_cast<int>(cut("").size()) == kLineBytes - 1 && cut("") == body, "ring: ASCII only, unchanged");
    const std::string a3 = "\xE3\x81\x82";       // あ, 3 bytes
    const std::string e4 = "\xF0\x9F\x98\x80";   // a 4-byte character
    Check(cut(a3) == body.substr(0, body.size() - 3) + a3, "ring: a whole 3-byte character at the end, unchanged");
    Check(cut(e4) == body.substr(0, body.size() - 4) + e4, "ring: a whole 4-byte character at the end, unchanged");
    Check(cut(a3.substr(0, 1)) == body.substr(0, body.size() - 1), "ring: 1 of 3 bytes dropped");
    Check(cut(a3.substr(0, 2)) == body.substr(0, body.size() - 2), "ring: 2 of 3 bytes dropped");
    for (int k = 1; k <= 3; ++k) {
        Check(cut(e4.substr(0, k)) == body.substr(0, body.size() - k), "ring: " + std::to_string(k) + " of 4 bytes dropped");
    }
    Check(WholeUtf8Length("ab", 2) == 2 && WholeUtf8Length("", 0) == 0 && WholeUtf8Length("\xE3", 1) == 0 &&
              WholeUtf8Length("a\x81\x82", 3) == 3,
          "ring: WholeUtf8Length (stray continuation bytes left as they are)");
    for (int i = 0; i < kRingLines; ++i) r.ring.Push("I (3) a: more", 13);
    Check(!r.ring.Read(3, out) && r.ring.Read(r.ring.Newest() - kRingLines + 1, out) &&
              !r.ring.Read(r.ring.Newest() - kRingLines, out),
          "ring: the oldest lines go");
    Check(!r.ring.Read(r.ring.Newest() + 1, out), "ring: a line not yet come");
}

// The note of records lost is added to the text written, not kept in it.
void DroppedNote() {
    using namespace diag;
    const std::string text = "==== record\n";
    Check(WithDroppedNote(text, 0) == text, "dropped note: none for 0");
    const std::string once = WithDroppedNote(text, 3);
    Check(once == text + "==== 3 record(s) dropped: the card was away too long\n\n" && text == "==== record\n",
          "dropped note: after the text, the text itself unchanged");
    Check(WithDroppedNote(text, 3) == once, "dropped note: a second try writes the same (not twice)");
}

void Classes() {
    using namespace diag;
    auto c = [](const char* s) { return Classify(s, static_cast<int>(std::strlen(s))); };
    Check(c("E (123) page_view: no memory for the page").starts, "classify: an error starts");
    Check(c("W (123) epd_eink4p: TPS power-on retry 1/3").starts, "classify: a warning starts");
    Check(!c("I (123) page_view: shown").starts && c("I (123) page_view: shown").level == 'I', "classify: info does not");
    Check(!c("not a log line").starts && c("not a log line").level == 0, "classify: other text does not");
    Check(!c("E (12) nocolon").starts, "classify: no tag, no record");
    // The quiet list.
    const char* quiet[] = {
        "W (1070) PowerHw: boot reset_reason=11 previous_sleep: valid=1 cycle=2 phase=9 applied=0xf",
        "W (1070) PowerHw: sleep regs replay: div=0x0 ctrl=0x0 analog=0x0 bias=0x0",
        "W (1200) i2c.common: GPIO 1 is not usable, maybe conflict with others",
        "W (3000) Bh1098: VCOM read failed reply='AT ERROR'",
        "W (3000) cominkos_plus: panel VCOM record unavailable; board default -1200 mV kept",
        "W (1300) epd_dram: hl FB in PSRAM: front+back+diff=1624 KB; dirty_cols INTERNAL=608 B",
        "E (1300) gpio: gpio_install_isr_service(568): GPIO isr service already installed",
        "W (9000) diag: a record not written to the card (again in 60 s)",
    };
    bool all_quiet = true;
    for (const char* q : quiet) all_quiet = all_quiet && !c(q).starts;
    Check(all_quiet, "classify: the start-up's known lines and diag's own are quiet");
    Check(c("W (1) PowerHw: something else").starts, "classify: the tag alone is not quiet");
    Check(c("E (1) gpio: gpio_set_level failed").starts, "classify: the text's start matters");
    // The key: digits aside.
    Check(c("W (100) hw_image: 1433x2024 444: needs 10210 KB").key == c("W (999) hw_image: 1429x2024 444: needs 9 KB").key,
          "key: other numbers, the same line");
    Check(c("W (100) hw_image: needs memory").key != c("W (100) hw_image: needs time").key, "key: other text");
    Check(c("W (100) a: x").key != c("E (100) a: x").key, "key: other level");
}

void Records() {
    using namespace diag;
    char out[kLineBytes];
    {
        Ring r;
        uint32_t t = 1000;
        for (int i = 0; i < 60; ++i) r.Log("I (1) a: before " + std::to_string(i), t);
        Check(r.Log("E (2) a: boom", t), "record: an error opens one");
        const uint32_t trig = r.ring.Newest();
        Record rec;
        Check(!r.trigger.Take(r.ring.Newest(), t, false, &rec), "record: not yet (the lines after)");
        Check(!r.Log("E (3) b: other", t), "record: another error while open is not one");
        // The other error was the first line after; kLinesAfter - 2 more leave one to come.
        for (int i = 0; i < kLinesAfter - 2; ++i) r.Log("I (4) a: after " + std::to_string(i), t + 10);
        Check(!r.trigger.Take(r.ring.Newest(), t + 10, false, &rec), "record: one line after still to come");
        r.Log("I (4) a: last", t + 20);
        Check(r.trigger.Take(r.ring.Newest(), t + 20, false, &rec), "record: the lines after in, taken");
        Check(rec.trigger == trig && rec.first == trig - kLinesBefore + 1 && rec.last == trig + kLinesAfter &&
                  rec.missed == 1 && rec.repeats == 0,
              "record: 40 lines before (with it), 10 after, the other error counted");
        Check(r.ring.Read(rec.first, out) && std::strstr(out, "before 21") != nullptr, "record: its first line");
        Check(!r.trigger.Open(), "record: closed after taking");
        // Too soon: within kRecordGapMs.
        Check(!r.Log("E (5) c: soon", t + 100), "record: none within the gap");
        // The same line (other numbers) again within kRepeatMs: counted.
        Check(!r.Log("E (6) a: boom", t + kRecordGapMs + 1), "record: the same line again is not one");
        Check(r.Log("E (7) d: new", t + kRecordGapMs + 2), "record: another line after the gap is");
        Check(r.trigger.Take(r.ring.Newest(), t + kRecordGapMs + 2 + kRecordCloseMs, false, &rec),
              "record: closed by time without lines after");
        Check(rec.last == rec.trigger && rec.missed == 1 && rec.repeats == 1,
              "record: up to the newest line; the skipped ones counted");
        Check(r.Log("E (8) a: boom", t + kRecordGapMs + 3 + kRepeatMs), "record: a later line starts one");
        Check(r.trigger.Take(r.ring.Newest(), t, true, &rec), "record: forced (before a sleep)");
        const std::string head = FormatRecordHeader("2026-11-30 21:05:12", 61234, "fw 1 a", rec, 2);
        Check(head == "==== 2026-11-30 21:05:12 up=61.2s fw=fw_1_a lines=40 lost=2 same_skipped=0 other_skipped=0\n",
              "record: header line");
        r.trigger.Reset();
        Check(!r.trigger.Open() && r.Log("E (9) a: boom", t + kRecordGapMs + 4 + kRepeatMs),
              "record: after a reset, a line starts one at once");
    }
    {
        // At the very start: fewer lines before than kLinesBefore.
        Ring r;
        r.Log("I (1) a: one", 0);
        Check(r.Log("E (1) a: early", 0), "record: early error");
        Record rec;
        Check(r.trigger.Take(r.ring.Newest(), 0, true, &rec) && rec.first == 1 && rec.last == 2,
              "record: from line 1");
    }
    {
        // Lines overwritten before the record is read: the reader sees them gone.
        Ring r;
        r.Log("E (1) a: first", 0);
        for (int i = 0; i < kRingLines + 5; ++i) r.Log("I (1) a: flood", 1);
        Record rec;
        Check(r.trigger.Take(r.ring.Newest(), 1, false, &rec), "flood: taken");
        int lost = 0;
        for (uint32_t s = rec.first; s <= rec.last; ++s) lost += r.ring.Read(s, out) ? 0 : 1;
        Check(lost == static_cast<int>((r.ring.Newest() - kRingLines + 1) - rec.first) && lost > 0,
              "flood: the overwritten lines counted as lost");
    }
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: diag_test WORKDIR\n");
        return 2;
    }
    const std::string work = argv[1];
    _mkdir(work.c_str());
    Buckets();
    Counts(work);
    FailLine();
    Names();
    Limits(work);
    RingLines();
    DroppedNote();
    Classes();
    Records();
    std::printf("%s (%d failure%s)\n", g_failures == 0 ? "PASS" : "FAILED", g_failures, g_failures == 1 ? "" : "s");
    return g_failures == 0 ? 0 : 1;
}
