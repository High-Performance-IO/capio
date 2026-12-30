#include "storage/file/sector_map.hpp"

#include <gtest/gtest.h>

#include <utility>
#include <vector>

#include "common/constants.hpp"

namespace {
using Sectors = std::vector<std::pair<off64_t, off64_t>>;
}

TEST(SectorMapTest, EmptyMapHasNoData) {
    SectorMap sectors;
    EXPECT_TRUE(sectors.empty());
    EXPECT_EQ(sectors.fileSize(), 0);
    EXPECT_TRUE(sectors.sectors().empty());
    EXPECT_EQ(sectors.sectorEnd(0), CAPIO_SECTOR_NOT_FOUND);
    EXPECT_EQ(sectors.seekData(0), -1);
    EXPECT_EQ(sectors.seekHole(0), -1);
}

TEST(SectorMapTest, KeepsDisjointSectorsInOffsetOrder) {
    SectorMap sectors;
    sectors.insert(5, 7);
    sectors.insert(1, 3);
    EXPECT_EQ(sectors.sectors(), (Sectors{{1, 3}, {5, 7}}));
    EXPECT_EQ(sectors.fileSize(), 7);
}

TEST(SectorMapTest, MergesOverlappingAndAdjacentSectors) {
    SectorMap sectors;
    sectors.insert(1, 3);
    sectors.insert(5, 7);
    sectors.insert(2, 6);
    EXPECT_EQ(sectors.sectors(), (Sectors{{1, 7}}));

    sectors.insert(9, 11);
    sectors.insert(7, 9);
    EXPECT_EQ(sectors.sectors(), (Sectors{{1, 11}}));
}

TEST(SectorMapTest, HandlesNestedAndSameEdgeSectors) {
    SectorMap sectors;
    sectors.insert(1, 4);
    sectors.insert(2, 3);
    EXPECT_EQ(sectors.sectors(), (Sectors{{1, 4}}));
    sectors.insert(1, 3);
    EXPECT_EQ(sectors.sectors(), (Sectors{{1, 4}}));
    sectors.insert(2, 4);
    EXPECT_EQ(sectors.sectors(), (Sectors{{1, 4}}));
}

TEST(SectorMapTest, FindsSectorEndsAndHoles) {
    SectorMap sectors;
    sectors.insert(2, 4);
    sectors.insert(6, 8);
    EXPECT_EQ(sectors.sectorEnd(1), CAPIO_SECTOR_NOT_FOUND);
    EXPECT_EQ(sectors.sectorEnd(2), 4);
    EXPECT_EQ(sectors.sectorEnd(4), 4);
    EXPECT_EQ(sectors.sectorEnd(5), CAPIO_SECTOR_NOT_FOUND);
    EXPECT_EQ(sectors.sectorEnd(7), 8);
    EXPECT_EQ(sectors.sectorEnd(9), CAPIO_SECTOR_NOT_FOUND);
}

TEST(SectorMapTest, SeeksDataLikeLinux) {
    SectorMap sectors;
    EXPECT_EQ(sectors.seekData(-1), -1);
    EXPECT_EQ(sectors.seekData(0), -1);
    sectors.insert(0, 1000);
    EXPECT_EQ(sectors.seekData(0), 0);
    EXPECT_EQ(sectors.seekData(100), 100);
    EXPECT_EQ(sectors.seekData(1000), -1);
    sectors.insert(2000, 3000);
    EXPECT_EQ(sectors.seekData(1500), 2000);
}

TEST(SectorMapTest, SeeksHolesLikeLinux) {
    SectorMap sectors;
    EXPECT_EQ(sectors.seekHole(-1), -1);
    EXPECT_EQ(sectors.seekHole(0), -1);
    sectors.insert(0, 1000);
    EXPECT_EQ(sectors.seekHole(0), 1000);
    EXPECT_EQ(sectors.seekHole(100), 1000);
    EXPECT_EQ(sectors.seekHole(1000), -1);
    sectors.insert(2000, 3000);
    EXPECT_EQ(sectors.seekHole(1500), 1500);
    EXPECT_EQ(sectors.seekHole(2500), 3000);
}

TEST(SectorMapTest, ClearRemovesEverySector) {
    SectorMap sectors;
    sectors.insert(0, 10);
    sectors.clear();
    EXPECT_TRUE(sectors.empty());
    EXPECT_EQ(sectors.fileSize(), 0);
    EXPECT_TRUE(sectors.sectors().empty());
}
