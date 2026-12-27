#ifndef CAPIO_SERVER_STORAGE_SECTOR_MAP_HPP
#define CAPIO_SERVER_STORAGE_SECTOR_MAP_HPP

#include <new>
#include <set>
#include <sys/types.h>
#include <utility>
#include <vector>

#include "common/platform.hpp"

/**
 * @brief The sparse, half-open data ranges of a file.
 *
 * The containing file synchronizes access and keeps compound sector and buffer critical sections
 * intact. Sectors are ordered by their starting offset.
 */
class SectorMap {
    /**
     * @brief Compare sectors by starting offset.
     */
    struct CompareSectors {
        /**
         * @brief Compare two sectors by starting offset.
         * @param lhs The first sector.
         * @param rhs The second sector.
         * @return true if @p lhs starts before @p rhs.
         */
        bool operator()(const std::pair<off64_t, off64_t> &lhs,
                        const std::pair<off64_t, off64_t> &rhs) const;
    };

    /// @brief The valid data ranges, each stored as [start, end).
    std::set<std::pair<off64_t, off64_t>, CompareSectors> _sectors;

  public:
    /**
     * @brief Insert a data range, merging every overlapping sector and an adjacent sector reached
     * by the merge.
     * @param new_start Starting offset of the data.
     * @param new_end Ending offset of the data.
     * @return The stored [start, end) range after merging.
     * @throws std::bad_alloc If the merged sector cannot be allocated.
     */
    std::pair<off64_t, off64_t> insert(off64_t new_start, off64_t new_end);

    /** @brief Remove every data range. */
    void clear();

    /** @return true if there is no data range. */
    [[nodiscard]] bool empty() const;

    /** @return The end of the last sector, or zero if there is no sector. */
    [[nodiscard]] off64_t fileSize() const;

    /**
     * @brief Copy the data ranges.
     * @return The sectors in order of starting offset.
     * @throws std::bad_alloc If the snapshot cannot be allocated.
     */
    [[nodiscard]] std::vector<std::pair<off64_t, off64_t>> sectors() const;

    /**
     * @brief Find the end of the sector containing an offset.
     * @param offset Position to check.
     * @return End offset of the sector, or CAPIO_SECTOR_NOT_FOUND if the offset is in a hole.
     */
    [[nodiscard]] off64_t sectorEnd(off64_t offset) const;

    /**
     * @brief Find the first data at or after an offset, as Linux seekData does.
     * @param offset Start searching from here.
     * @return The data offset, or -1 when there is none.
     */
    [[nodiscard]] off64_t seekData(off64_t offset) const;

    /**
     * @brief Find the first hole at or after an offset, as Linux seekHole does.
     * @param offset Start searching from here.
     * @return The hole offset, or -1 when there is none.
     */
    [[nodiscard]] off64_t seekHole(off64_t offset) const;
};

#endif // CAPIO_SERVER_STORAGE_SECTOR_MAP_HPP
