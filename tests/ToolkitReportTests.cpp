// DriveToolkit
// SPDX-License-Identifier: GPL-3.0-or-later

#include "../windirstat/ReportSupport.h"

#include <cassert>
#include <chrono>
#include <iterator>

using namespace DriveToolkit;

int main()
{
    assert(CsvField("a,\"b\"\r\n") == "\"a,\"\"b\"\"\r\n\"");
    assert(JsonString("a\\\"\n\t") == "\"a\\\\\\\"\\u000a\\u0009\"");
    assert(PhotoSampleSize(0, 20) == 0);
    assert(PhotoSampleSize(1, 100) == 0);
    assert(PhotoSampleSize(2, 1) == 1);
    assert(PhotoSampleSize(2, 100) == 1);
    assert(PhotoSampleSize(5, 50) == 2);
    assert(PhotoSampleSize(7, 50) == 4);
    assert(PhotoSampleSize(100, 100) == 99);
    assert(PhotoSample(1, 100, 0, "C:\\source").empty());

    const auto sample = PhotoSample(1000, 20, 42, "C:\\source");
    assert(sample.size() == 200 && sample.back() < 1000);
    assert(std::ranges::adjacent_find(sample) == sample.end());
    assert(sample == PhotoSample(1000, 20, 42, "C:\\source"));
    assert(sample != PhotoSample(1000, 20, 43, "C:\\source"));
    assert(sample != PhotoSample(1000, 20, 42, "C:\\another-source"));

    assert(AuditPercentage(1, 100) == 1);
    assert(AuditPercentage(1, 49) == 0);
    assert(AuditPercentage(1, 50) == 1);
    assert(AuditPercentage(3, 100) == 3);
    assert(RandomSample(1, 1, 42, "singleton") == std::vector<size_t>{0});
    assert(RandomSample(100, 8, 42, "documents") == RandomSample(100, 8, 42, "documents"));
    assert(ClassifyPhotoAuditFile(L"IMG.JPG") == PhotoAuditKind::Photo);
    assert(ClassifyPhotoAuditFile(L"IMG.CR3") == PhotoAuditKind::Photo);
    assert(ClassifyPhotoAuditFile(L"IMG.JPG.xmp") == PhotoAuditKind::Companion);
    assert(ClassifyPhotoAuditFile(L"IMG.txt") == PhotoAuditKind::Other);
    const PhotoAuditFile photoFolder[]{
        {L"IMG.JPG", PhotoAuditKind::Photo, true},
        {L"img.CR3", PhotoAuditKind::Photo, false},
        {L"IMG.JPG.xmp", PhotoAuditKind::Companion, false},
        {L"IMG.mov", PhotoAuditKind::Companion, false},
        {L"other.mov", PhotoAuditKind::Companion, true},
        {L"IMG.txt", PhotoAuditKind::Other, true},
        {L"NEXT.png", PhotoAuditKind::Photo, true},
    };
    assert((GroupPhotoAuditFiles(photoFolder, true) == std::vector<std::vector<size_t>>{{0, 1, 2, 3}, {6}}));
    assert((GroupPhotoAuditFiles(photoFolder, false) == std::vector<std::vector<size_t>>{{0}, {6}}));
    assert(SelectPhotoAuditGroups({}, 20, "scope").empty());
    assert(SelectPhotoAuditGroups({true, false, true, false}, 20, "scope") == (std::vector<size_t>{0, 2}));
    assert(SelectPhotoAuditGroups({false, false, false}, 20, "scope").size() == 1);
    assert(SelectPhotoAuditGroups({true, false, true, false}, 100, "scope") == (std::vector<size_t>{0, 1, 2, 3}));
    const std::vector<bool> twoSingles{true, false, false, false, true, false, false, false, false, false};
    const auto photos = SelectPhotoAuditGroups(twoSingles, 40, "scope");
    assert(photos.size() == 4 && photos.front() == 0 && std::ranges::find(photos, 4) != photos.end());
    assert(photos == SelectPhotoAuditGroups(twoSingles, 40, "scope"));
    const auto systematic = SystematicSample(100, 11, 74);
    assert(systematic.size() == 11 && systematic.back() < 100);
    assert(std::ranges::adjacent_find(systematic) == systematic.end());
    assert(SystematicSample(3, 3, 9) == (std::vector<size_t>{0, 1, 2}));

    const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto dir = std::filesystem::temp_directory_path() / ("drivetoolkit-test-" + std::to_string(suffix));
    assert(std::filesystem::create_directory(dir));
    {
        ReportParts report(dir, "test.csv", 2, "header");
        report.Write("row1");
        report.Write("row2");
        report.Write("row3");
        report.Finish();
        assert(report.Parts() == 2 && report.Rows() == 3);
    }
    const auto read = [&](const char* name)
    {
        std::ifstream stream(dir / name, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream), {});
    };
    assert(read("test.csv") == "header\r\nrow1\r\nrow2\r\n");
    assert(read("test_part002.csv") == "header\r\nrow3\r\n");
    std::filesystem::remove_all(dir);
}
