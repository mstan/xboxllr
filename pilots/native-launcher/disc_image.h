#ifndef XBOXLLR_DISC_IMAGE_H
#define XBOXLLR_DISC_IMAGE_H
#include <recomp_image/xdvdfs.hpp>
#include "fatx_volume.hpp"
namespace xboxllr_disc {
inline unsigned content_partition=0;
inline std::string content_image;
inline std::vector<unsigned char> image(const char *path,uint64_t *source_size=nullptr) {
    const auto name=std::filesystem::u8path(path?path:"");
    auto extension=name.extension().u8string();
    std::transform(extension.begin(),extension.end(),extension.begin(),[](unsigned char c){return char(std::tolower(c));});
    if(extension==".iso" || extension==".xiso")
        return recomp_image::read_xdvdfs_root_file(path,"default.xbe",0x178,source_size);
    if(content_partition && (extension==".img" || extension==".raw" || extension==".bin" || extension==".qcow2")) {
        xllr::storage::XboxDisk disk(name.u8string(),false);
        if(content_partition>=6 || !disk.partitions[content_partition])
            throw std::runtime_error("The original image has no selected FATX partition");
        auto& volume=*disk.partitions[content_partition];
        const auto entry=volume.lookup(content_image);
        if(entry.directory() || entry.size()<0x178 || entry.size()>8*1024*1024)
            throw std::runtime_error("The original image has no supported executable");
        std::vector<unsigned char> result(entry.size());
        if(volume.read(entry,0,result.data(),result.size())!=result.size())
            throw std::runtime_error("The original executable is incomplete");
        if(source_size)*source_size=std::filesystem::file_size(name);
        return result;
    }
    return recomp_image::read_bounded_file(path,source_size);
}
}
#endif
