/**
 * @file sector_map.cpp
 * @brief Implementation of SectorMap interval merging and seek queries.
 */

#include "storage/file/sector_map.hpp"

#include <algorithm>
#include <climits>
#include <iterator>

#include "common/constants.hpp"

bool SectorMap::CompareSectors::operator()(const std::pair<off64_t, off64_t> &lhs,
                                           const std::pair<off64_t, off64_t> &rhs) const {
    return lhs.first < rhs.first;
}

std::pair<off64_t, off64_t> SectorMap::_insert(off64_t new_start, off64_t new_end) {
    // First sector whose start >= new_start
    auto it_start = _sectors.lower_bound({new_start, LLONG_MIN});

    // Check if the previous sector reaches into our range
    if (it_start != _sectors.begin()) {
        if (const auto it_prev = std::prev(it_start); it_prev->second >= new_start) {
            new_start = it_prev->first;
            new_end   = std::max(new_end, it_prev->second);
            it_start  = it_prev;
        }
    }

    // First sector whose start > new_end. Sectors do not include their end, so one that starts
    // at new_end is adjacent, and merged; the comparator only looks at the start
    const auto it_end = _sectors.upper_bound({new_end, LLONG_MIN});

    // Absorb the right edge of the last overlapping sector if needed
    if (it_end != _sectors.begin()) {
        if (const auto it_last = std::prev(it_end); it_last->second > new_end) {
            new_end = it_last->second;
        }
    }

    _sectors.erase(it_start, it_end);
    _sectors.emplace(new_start, new_end);
    return {new_start, new_end};
}

void SectorMap::_clear() { _sectors.clear(); }

off64_t SectorMap::_fileSize() const {
    if (_sectors.empty()) {
        return 0;
    }
    return _sectors.rbegin()->second;
}

std::pair<off64_t, off64_t> SectorMap::insert(off64_t new_start, off64_t new_end) {
    const std::lock_guard lock(_mutex);
    return _insert(new_start, new_end);
}

void SectorMap::clear() {
    const std::lock_guard lock(_mutex);
    _clear();
}

bool SectorMap::empty() const {
    const std::shared_lock lock(_mutex);
    return _sectors.empty();
}

off64_t SectorMap::fileSize() const {
    const std::shared_lock lock(_mutex);
    return _fileSize();
}

std::vector<std::pair<off64_t, off64_t>> SectorMap::sectors() const {
    const std::shared_lock lock(_mutex);
    return {_sectors.begin(), _sectors.end()};
}

off64_t SectorMap::sectorEnd(const off64_t offset) const {
    const std::shared_lock lock(_mutex);
    if (_sectors.empty()) {
        return CAPIO_SECTOR_NOT_FOUND;
    }

    if (auto it = _sectors.upper_bound(std::make_pair(offset, 0)); it != _sectors.begin()) {
        --it;
        if (offset <= it->second) {
            return it->second;
        }
    }

    return CAPIO_SECTOR_NOT_FOUND;
}

off64_t SectorMap::seekData(const off64_t offset) const {
    const std::shared_lock lock(_mutex);
    // As Linux: the first data at or after offset, or -1 (ENXIO) when there is none
    if (offset < 0) {
        return -1;
    }
    for (const auto &[start, end] : _sectors) {
        if (offset < end) {
            return std::max(offset, start);
        }
    }
    return -1;
}

off64_t SectorMap::seekHole(const off64_t offset) const {
    const std::shared_lock lock(_mutex);
    // As Linux: the first hole at or after offset, the end of the file being one, or -1 (ENXIO)
    // at or past the end
    if (offset < 0 || _sectors.empty() || offset >= _sectors.rbegin()->second) {
        return -1;
    }
    off64_t hole = offset;
    for (const auto &[start, end] : _sectors) {
        if (start > hole) {
            break;
        }
        hole = std::max(hole, end);
    }
    return hole;
}
