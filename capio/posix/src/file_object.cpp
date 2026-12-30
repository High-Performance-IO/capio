/**
 * @file file_object.cpp
 * @brief Implementation of `FileObject`.
 */
#include "utils/file_object.hpp"

FileObject::FileObject(std::string path, const off64_t offset, const off64_t size, const int flags,
                       const bool cloexec)
    : DescriptorObject(flags, cloexec), _path(std::move(path)),
      _offset(std::make_shared<off64_t>(offset)), _size(size) {}

std::shared_ptr<DescriptorObject> FileObject::duplicate() {
    // The copy constructor is private: make_shared cannot reach it
    return std::shared_ptr<FileObject>(new FileObject(*this));
}
