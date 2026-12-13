#include "skin_images.h"
#include "../../../utils/crypto/strcrypt.h"
#include "../../../utils/log/log.h"
#include "patterns.h"

#include <Windows.h>
#include <dxgiformat.h>
#include <dxgitype.h>
#include <dcommon.h>
#include <wincodec.h>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "../../../interfaces/interfaces.h"
#include "../../../utils/memory/patternscan/patternscan.h"
#include "../../../utils/memory/signatures/signatures.h"
#include "../../../utils/memory/vfunc/vfunc.h"
#include "cs2/datatypes/cutlbuffer/cutlbuffer.h"

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

namespace
{
constexpr std::uint64_t MAX_IMAGE_FILE_SIZE = 32ULL * 1024ULL * 1024ULL;
    constexpr unsigned int MAX_TEXTURE_DIMENSION = 4096;
    constexpr float SVG_RASTER_SCALE = 2.0f;
    constexpr std::size_t STICKER_LOAD_BUDGET_PER_FRAME = 8;

    constexpr std::uint32_t RESOURCE_BLOCK_DATA = 0x41544144;
    constexpr std::uint32_t VTEX_EXTRA_COMPRESSED_MIP_SIZE = 4;

    constexpr std::uint8_t VTEX_DXT1 = 1;
    constexpr std::uint8_t VTEX_DXT5 = 2;
    constexpr std::uint8_t VTEX_RGBA8888 = 4;
    constexpr std::uint8_t VTEX_JPEG_RGBA8888 = 15;
    constexpr std::uint8_t VTEX_PNG_RGBA8888 = 16;
    constexpr std::uint8_t VTEX_JPEG_DXT5 = 17;
    constexpr std::uint8_t VTEX_PNG_DXT5 = 18;
    constexpr std::uint8_t VTEX_BC6H = 19;
    constexpr std::uint8_t VTEX_BC7 = 20;
    constexpr std::uint8_t VTEX_ATI2N = 21;
    constexpr std::uint8_t VTEX_ATI1N = 27;
    constexpr std::uint8_t VTEX_BGRA8888 = 28;
    constexpr std::uint8_t VTEX_WEBP_RGBA8888 = 29;
    constexpr std::uint8_t VTEX_WEBP_DXT5 = 30;

    using RasteriseSvgFn = bool(__fastcall*)(
        const char* svgData,
        unsigned int svgDataLength,
        CUtlBuffer* outputBuffer,
        unsigned int* textureWidth,
        unsigned int* textureHeight,
        float scale,
        void* unknown
        );

    struct VtexInfo
    {
        std::size_t dataOffset = 0;
        std::uint16_t width = 0;
        std::uint16_t height = 0;
        std::uint16_t depth = 0;
        std::uint8_t format = 0;
        std::uint8_t mipLevels = 0;
        bool compressedMips = false;
        bool hasMipSizeTable = false;
        std::vector<std::uint32_t> mipSizes;
    };

    ID3D11Device* g_device = nullptr;
    RasteriseSvgFn g_rasteriseSvg = nullptr;
    IWICImagingFactory* g_wicFactory = nullptr;
    bool g_comInitialized = false;

    std::unordered_map<std::string, SkinImages::Image> g_images;
    std::unordered_set<std::string> g_failedImages;
    std::unordered_map<std::string, std::uint64_t> g_imageLastUse;
    std::uint64_t g_imageCacheFrame = 0;

    constexpr std::size_t ITEM_IMAGE_CACHE_LIMIT_BYTES = 96u * 1024u * 1024u;
    constexpr std::size_t ITEM_IMAGE_CACHE_TARGET_BYTES = 72u * 1024u * 1024u;

    std::size_t EstimateImageBytes(const SkinImages::Image& image)
    {
        return static_cast<std::size_t>(image.width) * image.height * 4u;
    }

    void TouchMainImage(const std::string& path)
    {
        g_imageLastUse[path] = g_imageCacheFrame;
    }

    std::unordered_map<std::string, SkinImages::Image> g_stickerImages;
    std::unordered_set<std::string> g_failedStickerImages;
    std::unordered_map<std::string, SkinImages::Image> g_stickerThumbnailImages;
    std::unordered_set<std::string> g_failedStickerThumbnailImages;
    std::unordered_map<std::string, std::uint64_t> g_stickerThumbnailLastUse;
    std::unordered_map<int, std::string> g_stickerResolvedPaths;
    unsigned g_imageFailureLogCount=0;

    constexpr std::size_t STICKER_THUMBNAIL_CACHE_LIMIT_BYTES = 32u * 1024u * 1024u;
    constexpr std::size_t STICKER_THUMBNAIL_CACHE_TARGET_BYTES = 24u * 1024u * 1024u;

    void LogImageFailure(const std::string& path,const char* stage)
    {
        if(g_imageFailureLogCount++>=48) return;
        EvoLog::File(CRYPT("evo_images.log"),"[evo-images] load failed: stage=%s path=%s",stage,path.c_str());
    }

    bool ReadGameFile(const std::string& path, std::vector<std::uint8_t>& output)
    {
        output.clear();

        if (!I::FileSystem || path.empty())
        {
            std::printf("[ evo ] skin image file access unavailable: path=%s filesystem=%s\n",
                path.c_str(), I::FileSystem ? "ready" : "missing");
            return false;
        }

        void* handle = I::FileSystem->Open(path.c_str(), "r", "GAME");

        if (!handle)
        {
            LogImageFailure(path,"open");
            std::printf("[ evo ] skin image open failed: path=%s slot=13 pathID=GAME\n", path.c_str());
            return false;
        }

        std::uint64_t size = I::FileSystem->Size(handle);

        // some Source 2 search-path handles (notably assets served from VPKs)
        // return zero from Size(handle), even though Open produced a valid
        // readable handle. Resolve the length using the documented Seek/Tell
        // pair on that same handle instead of failing every icon load.
        const char* sizeSource = "Size";

        if (size == 0)
        {
            I::FileSystem->Seek(handle, 0, 2); // FILESYSTEM_SEEK_TAIL
            size = I::FileSystem->Tell(handle);
            I::FileSystem->Seek(handle, 0, 0); // FILESYSTEM_SEEK_HEAD
            sizeSource = "SeekTell";
        }

        if (size == 0 || size > MAX_IMAGE_FILE_SIZE)
        {
            LogImageFailure(path,"size");
            std::printf("[ evo ] skin image size invalid: path=%s size=%llu source=%s\n",
                path.c_str(), static_cast<unsigned long long>(size), sizeSource);
            I::FileSystem->Close(handle);
            return false;
        }

        output.resize(static_cast<std::size_t>(size));

        const int readResult = I::FileSystem->Read(
            output.data(), static_cast<int>(size), handle);
        I::FileSystem->Close(handle);

        if (readResult != static_cast<int>(size))
        {
            LogImageFailure(path,"read");
            std::printf("[ evo ] skin image read failed: path=%s expected=%llu read=%d\n",
                path.c_str(),
                static_cast<unsigned long long>(size),
                readResult);
            output.clear();
            return false;
        }

        return true;
    }

    bool ExtractSvgData(const std::vector<std::uint8_t>& fileData, std::string& svgData)
    {
        svgData.clear();

        if (fileData.empty())
            return false;

        const std::string compiledData(reinterpret_cast<const char*>(fileData.data()), fileData.size());

        const std::size_t svgStart = compiledData.find("<svg");

        if (svgStart == std::string::npos)
            return false;

        constexpr const char* SVG_END = "</svg>";

        const std::size_t svgEnd = compiledData.find(SVG_END, svgStart);

        if (svgEnd == std::string::npos)
            return false;

        const std::size_t finalEnd = svgEnd + std::char_traits<char>::length(SVG_END);

        if (finalEnd <= svgStart)
            return false;

        svgData.assign(compiledData.data() + svgStart, finalEnd - svgStart);
        return !svgData.empty();
    }

    bool CreateTexture(const void* rgba, unsigned int width, unsigned int height, SkinImages::Image& output)
    {
        output = {};

        if (!g_device || !rgba)
            return false;

        if (width == 0 || height == 0 || width > MAX_TEXTURE_DIMENSION || height > MAX_TEXTURE_DIMENSION)
            return false;

        D3D11_TEXTURE2D_DESC textureDesc{};
        textureDesc.Width = width;
        textureDesc.Height = height;
        textureDesc.MipLevels = 1;
        textureDesc.ArraySize = 1;
        textureDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        textureDesc.SampleDesc.Count = 1;
        textureDesc.Usage = D3D11_USAGE_IMMUTABLE;
        textureDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        D3D11_SUBRESOURCE_DATA initialData{};
        initialData.pSysMem = rgba;
        initialData.SysMemPitch = width * 4;

        ID3D11Texture2D* texture = nullptr;

        HRESULT result = g_device->CreateTexture2D(&textureDesc, &initialData, &texture);

        if (FAILED(result) || !texture)
            return false;

        D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
        viewDesc.Format = textureDesc.Format;
        viewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        viewDesc.Texture2D.MostDetailedMip = 0;
        viewDesc.Texture2D.MipLevels = 1;

        ID3D11ShaderResourceView* view = nullptr;

        result = g_device->CreateShaderResourceView(texture, &viewDesc, &view);
        texture->Release();

        if (FAILED(result) || !view)
            return false;

        output.texture = view;
        output.width = width;
        output.height = height;

        return true;
    }

    std::string GetEquipmentIconName(const ItemDefinitionInfo& item)
    {
        std::string name = !item.itemName.empty() ? item.itemName : item.simpleWeaponName;

        if (name.empty())
            return {};

        constexpr const char* WEAPON_PREFIX = "weapon_";
        constexpr std::size_t WEAPON_PREFIX_LENGTH = 7;

        if (name.compare(0, WEAPON_PREFIX_LENGTH, WEAPON_PREFIX) == 0)
            name.erase(0, WEAPON_PREFIX_LENGTH);

        return name;
    }

    std::string BuildEquipmentIconPath(const ItemDefinitionInfo& item)
    {
        const std::string name = GetEquipmentIconName(item);

        if (name.empty())
            return {};

        std::string path = "panorama/images/icons/equipment/";
        path.reserve(path.size() + name.size() + 7);
        path += name;
        path += ".vsvg_c";

        return path;
    }

    std::string BuildBaseWeaponImagePath(const ItemDefinitionInfo& item)
    {
        if (!item.isWeapon && !item.isKnife)
            return {};

        const std::string& name = !item.itemName.empty() ? item.itemName : item.simpleWeaponName;

        if (name.empty())
            return {};

        std::string path = "panorama/images/econ/weapons/base_weapons/";
        path.reserve(path.size() + name.size() + 12);
        path += name;
        path += "_png.vtex_c";
        return path;
    }

    const char* GetWearImageTier(float wear)
    {
        // CS's shipped econ thumbnails are grouped by wear. The buckets in
        // the menu map FN/MW -> light, FT -> medium, and WW/BS -> heavy.
        if (wear < 0.15f)
            return "light";
        if (wear < 0.38f)
            return "medium";
        return "heavy";
    }

    std::string BuildPaintKitImagePath(const ItemDefinitionInfo& item, const PaintKitInfo& paintKit, float wear)
    {
        if (item.itemName.empty() || paintKit.name.empty() || paintKit.id <= 0)
            return {};

        std::string path = "panorama/images/econ/default_generated/";
        path.reserve(path.size() + item.itemName.size() + paintKit.name.size() + 20);
        path += item.itemName;
        path += "_";
        path += paintKit.name;
        path += "_";
        path += GetWearImageTier(wear);
        path += "_png.vtex_c";

        return path;
    }

    std::string BuildAgentImagePath(const ItemDefinitionInfo& item)
    {
        if (!item.isAgent || item.itemName.empty())
            return {};

        std::string path = "panorama/images/econ/characters/";
        path.reserve(path.size() + item.itemName.size() + 12);
        path += item.itemName;
        path += "_png.vtex_c";
        return path;
    }

    int GetKnifePreviewPaintKitId(std::uint16_t definitionIndex)
    {
        switch (definitionIndex)
        {
        case 500: case 503: case 505: case 506: case 507: case 508: case 509:
        case 512: case 514: case 515: case 516: case 517: case 518: case 519:
        case 520: case 521: case 522: case 523: case 525: case 526:
            return 38; // fade fallback for the compact knife browser.
        default:
            return 0;
        }
    }

    int GetGlovePreviewPaintKitId(std::uint16_t definitionIndex)
    {
        switch (definitionIndex)
        {
        case 4725: return 10085; // broken Fang Gloves | Jade
        case 5027: return 10006; // bloodhound Gloves | Charred
        case 5030: return 10018; // sport Gloves | Superconductor
        case 5031: return 10013; // driver Gloves | Lunar Weave
        case 5032: return 10021; // hand Wraps | Slaughter
        case 5033: return 10026; // moto Gloves | Spearmint
        case 5034: return 10033; // specialist Gloves | Crimson Kimono
        case 5035: return 10057; // hydra Gloves | Emerald
        default: return 0;
        }
    }

    std::string NormalizeStickerMaterial(std::string material)
    {
        std::replace(material.begin(), material.end(), '\\', '/');

        while (!material.empty() && material.front() == '/')
            material.erase(material.begin());

        constexpr const char* prefixes[] = {
            "panorama/images/econ/stickers/",
            "materials/models/weapons/customization/stickers/",
            "models/weapons/customization/stickers/",
            "econ/stickers/"
        };

        for (const char* prefix : prefixes)
        {
            const std::size_t length = std::strlen(prefix);

            if (material.compare(0, length, prefix) == 0)
            {
                material.erase(0, length);
                break;
            }
        }

        constexpr const char* extensions[] = {
            ".vmat_c", ".vmat", ".vmt", ".vtf"
        };

        for (const char* extension : extensions)
        {
            const std::size_t length = std::strlen(extension);

            if (material.size() >= length &&
                material.compare(material.size() - length, length, extension) == 0)
            {
                material.erase(material.size() - length);
                break;
            }
        }

        return material;
    }

    std::string BuildStickerImagePathFromMaterial(const std::string& material, bool highResolution)
    {
        if (material.empty())
            return {};

        std::string path = "panorama/images/econ/stickers/";
        path.reserve(path.size() + material.size() + 24);
        path += material;
        path += highResolution ? "_1355_37_png.vtex_c" : "_png.vtex_c";
        return path;
    }

    const std::string& ResolveStickerImagePath(const StickerKitInfo& sticker)
    {
        static const std::string empty;

        if (sticker.id <= 0 || sticker.material.empty())
            return empty;

        if (const auto it = g_stickerResolvedPaths.find(sticker.id);
            it != g_stickerResolvedPaths.end())
        {
            return it->second;
        }

        const std::string material = NormalizeStickerMaterial(sticker.material);

        if (material.empty())
        {
            const auto [it, inserted] = g_stickerResolvedPaths.emplace(sticker.id, std::string{});
            return it->second;
        }

        std::string path = BuildStickerImagePathFromMaterial(material, false);

        // current CS2 ships the normal sticker inventory icons under this path.
        // a minority of older/special assets are only useful in the larger
        // 1355x37 inventory variant, so retain it as a transparent fallback.
        if (I::FileSystem && !I::FileSystem->Exists(path.c_str(), "GAME"))
        {
            std::string highResolution =
                BuildStickerImagePathFromMaterial(material, true);

            if (I::FileSystem->Exists(highResolution.c_str(), "GAME"))
                path = std::move(highResolution);
        }

        const auto [it, inserted] =
            g_stickerResolvedPaths.emplace(sticker.id, std::move(path));

        return it->second;
    }

    std::uint16_t ReadU16(const std::vector<std::uint8_t>& data, std::size_t offset)
    {
        if (offset > data.size() || sizeof(std::uint16_t) > data.size() - offset)
            return 0;

        std::uint16_t value = 0;
        std::memcpy(&value, data.data() + offset, sizeof(value));
        return value;
    }

    std::uint32_t ReadU32(const std::vector<std::uint8_t>& data, std::size_t offset)
    {
        if (offset > data.size() || sizeof(std::uint32_t) > data.size() - offset)
            return 0;

        std::uint32_t value = 0;
        std::memcpy(&value, data.data() + offset, sizeof(value));
        return value;
    }

    int DecompressLz4(const std::uint8_t* source, std::size_t sourceSize, std::uint8_t* destination, std::size_t destinationSize)
    {
        if (!source || !destination)
            return -1;

        const std::uint8_t* input = source;
        const std::uint8_t* inputEnd = source + sourceSize;

        std::uint8_t* output = destination;
        std::uint8_t* outputEnd = destination + destinationSize;

        while (input < inputEnd)
        {
            const std::uint8_t token = *input++;
            std::size_t literalLength = token >> 4;

            if (literalLength == 15)
            {
                std::uint8_t value = 255;

                while (value == 255)
                {
                    if (input >= inputEnd)
                        return -1;

                    value = *input++;
                    literalLength += value;
                }
            }

            if (literalLength > static_cast<std::size_t>(inputEnd - input) || literalLength > static_cast<std::size_t>(outputEnd - output))
                return -1;

            if (literalLength > 0)
            {
                std::memcpy(output, input, literalLength);
                input += literalLength;
                output += literalLength;
            }

            if (input >= inputEnd)
                return static_cast<int>(output - destination);

            if (inputEnd - input < 2)
                return -1;

            const std::uint16_t matchOffset = static_cast<std::uint16_t>(input[0] | (static_cast<std::uint16_t>(input[1]) << 8));
            input += 2;

            if (matchOffset == 0 || matchOffset > static_cast<std::size_t>(output - destination))
                return -1;

            std::size_t matchLength = token & 0x0F;

            if (matchLength == 15)
            {
                std::uint8_t value = 255;

                while (value == 255)
                {
                    if (input >= inputEnd)
                        return -1;

                    value = *input++;
                    matchLength += value;
                }
            }

            matchLength += 4;

            if (matchLength > static_cast<std::size_t>(outputEnd - output))
                return -1;

            std::uint8_t* match = output - matchOffset;

            // LZ4 matches may overlap their own output.
            while (matchLength--)
                *output++ = *match++;
        }

        return static_cast<int>(output - destination);
    }

    bool IsEncodedVtexFormat(std::uint8_t format)
    {
        return
            format == VTEX_JPEG_RGBA8888 ||
            format == VTEX_PNG_RGBA8888 ||
            format == VTEX_JPEG_DXT5 ||
            format == VTEX_PNG_DXT5 ||
            format == VTEX_WEBP_RGBA8888 ||
            format == VTEX_WEBP_DXT5;
    }

    bool IsBlockCompressedVtexFormat(std::uint8_t format)
    {
        return
            format == VTEX_DXT1 ||
            format == VTEX_DXT5 ||
            format == VTEX_BC6H ||
            format == VTEX_BC7 ||
            format == VTEX_ATI2N ||
            format == VTEX_ATI1N;
    }

    std::size_t GetVtexMipDataSize(
        std::uint8_t format,
        unsigned int width,
        unsigned int height,
        unsigned int depth)
    {
        width = (std::max)(1u, width);
        height = (std::max)(1u, height);
        depth = (std::max)(1u, depth);

        if (format == VTEX_RGBA8888 || format == VTEX_BGRA8888)
        {
            return
                static_cast<std::size_t>(width) *
                static_cast<std::size_t>(height) *
                static_cast<std::size_t>(depth) * 4u;
        }

        unsigned int blockBytes = 0;

        if (format == VTEX_DXT1 || format == VTEX_ATI1N)
            blockBytes = 8;
        else if (
            format == VTEX_DXT5 ||
            format == VTEX_BC6H ||
            format == VTEX_BC7 ||
            format == VTEX_ATI2N)
        {
            blockBytes = 16;
        }

        if (blockBytes == 0)
            return 0;

        const unsigned int blocksWide = (std::max)(1u, (width + 3u) / 4u);
        const unsigned int blocksHigh = (std::max)(1u, (height + 3u) / 4u);

        return
            static_cast<std::size_t>(blocksWide) *
            static_cast<std::size_t>(blocksHigh) *
            static_cast<std::size_t>(depth) *
            static_cast<std::size_t>(blockBytes);
    }

    DXGI_FORMAT GetVtexDxgiFormat(std::uint8_t format)
    {
        switch (format)
        {
        case VTEX_DXT1:
            return DXGI_FORMAT_BC1_UNORM;
        case VTEX_DXT5:
            return DXGI_FORMAT_BC3_UNORM;
        case VTEX_RGBA8888:
            return DXGI_FORMAT_R8G8B8A8_UNORM;
        case VTEX_BC6H:
            return DXGI_FORMAT_BC6H_UF16;
        case VTEX_BC7:
            return DXGI_FORMAT_BC7_UNORM;
        case VTEX_ATI2N:
            return DXGI_FORMAT_BC5_UNORM;
        case VTEX_ATI1N:
            return DXGI_FORMAT_BC4_UNORM;
        case VTEX_BGRA8888:
            return DXGI_FORMAT_B8G8R8A8_UNORM;
        default:
            return DXGI_FORMAT_UNKNOWN;
        }
    }

    unsigned int GetVtexRowPitch(
        std::uint8_t format,
        unsigned int width)
    {
        width = (std::max)(1u, width);

        if (format == VTEX_RGBA8888 || format == VTEX_BGRA8888)
            return width * 4u;

        unsigned int blockBytes = 0;

        if (format == VTEX_DXT1 || format == VTEX_ATI1N)
            blockBytes = 8;
        else if (
            format == VTEX_DXT5 ||
            format == VTEX_BC6H ||
            format == VTEX_BC7 ||
            format == VTEX_ATI2N)
        {
            blockBytes = 16;
        }

        if (blockBytes == 0)
            return 0;

        return (std::max)(1u, (width + 3u) / 4u) * blockBytes;
    }

    bool CreateNativeTexture(
        const void* data,
        unsigned int width,
        unsigned int height,
        DXGI_FORMAT format,
        unsigned int rowPitch,
        SkinImages::Image& output)
    {
        output = {};

        if (!g_device || !data || format == DXGI_FORMAT_UNKNOWN || rowPitch == 0)
            return false;

        if (width == 0 || height == 0 ||
            width > MAX_TEXTURE_DIMENSION ||
            height > MAX_TEXTURE_DIMENSION)
        {
            return false;
        }

        D3D11_TEXTURE2D_DESC textureDesc{};
        textureDesc.Width = width;
        textureDesc.Height = height;
        textureDesc.MipLevels = 1;
        textureDesc.ArraySize = 1;
        textureDesc.Format = format;
        textureDesc.SampleDesc.Count = 1;
        textureDesc.Usage = D3D11_USAGE_IMMUTABLE;
        textureDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        D3D11_SUBRESOURCE_DATA initialData{};
        initialData.pSysMem = data;
        initialData.SysMemPitch = rowPitch;

        ID3D11Texture2D* texture = nullptr;

        HRESULT result =
            g_device->CreateTexture2D(&textureDesc, &initialData, &texture);

        if (FAILED(result) || !texture)
            return false;

        ID3D11ShaderResourceView* view = nullptr;

        result =
            g_device->CreateShaderResourceView(texture, nullptr, &view);

        texture->Release();

        if (FAILED(result) || !view)
            return false;

        output.texture = view;
        output.width = width;
        output.height = height;
        return true;
    }

    bool DecodeEncodedImage(
        const std::uint8_t* data,
        std::size_t size,
        std::vector<std::uint8_t>& rgba,
        unsigned int& width,
        unsigned int& height)
    {
        rgba.clear();
        width = 0;
        height = 0;

        if (!g_wicFactory || !data || size == 0 || size > static_cast<std::size_t>(UINT_MAX))
            return false;

        IWICStream* stream = nullptr;
        IWICBitmapDecoder* decoder = nullptr;
        IWICBitmapFrameDecode* frame = nullptr;
        IWICFormatConverter* converter = nullptr;

        HRESULT result = g_wicFactory->CreateStream(&stream);

        if (SUCCEEDED(result))
        {
            result = stream->InitializeFromMemory(
                const_cast<BYTE*>(reinterpret_cast<const BYTE*>(data)),
                static_cast<DWORD>(size));
        }

        if (SUCCEEDED(result))
        {
            result = g_wicFactory->CreateDecoderFromStream(
                stream,
                nullptr,
                WICDecodeMetadataCacheOnDemand,
                &decoder);
        }

        if (SUCCEEDED(result))
            result = decoder->GetFrame(0, &frame);

        UINT imageWidth = 0;
        UINT imageHeight = 0;

        if (SUCCEEDED(result))
            result = frame->GetSize(&imageWidth, &imageHeight);

        if (SUCCEEDED(result) &&
            (imageWidth == 0 || imageHeight == 0 ||
             imageWidth > MAX_TEXTURE_DIMENSION ||
             imageHeight > MAX_TEXTURE_DIMENSION))
        {
            result = E_FAIL;
        }

        if (SUCCEEDED(result))
            result = g_wicFactory->CreateFormatConverter(&converter);

        if (SUCCEEDED(result))
        {
            result = converter->Initialize(
                frame,
                GUID_WICPixelFormat32bppRGBA,
                WICBitmapDitherTypeNone,
                nullptr,
                0.0,
                WICBitmapPaletteTypeCustom);
        }

        if (SUCCEEDED(result))
        {
            const std::size_t byteCount =
                static_cast<std::size_t>(imageWidth) *
                static_cast<std::size_t>(imageHeight) * 4u;

            if (byteCount > static_cast<std::size_t>(UINT_MAX))
            {
                result = E_FAIL;
            }
            else
            {
                rgba.resize(byteCount);

                result = converter->CopyPixels(
                    nullptr,
                    imageWidth * 4u,
                    static_cast<UINT>(byteCount),
                    rgba.data());
            }
        }

        if (converter)
            converter->Release();

        if (frame)
            frame->Release();

        if (decoder)
            decoder->Release();

        if (stream)
            stream->Release();

        if (FAILED(result))
        {
            rgba.clear();
            return false;
        }

        width = imageWidth;
        height = imageHeight;
        return true;
    }

    void DownsampleStickerThumbnail(std::vector<std::uint8_t>& rgba, unsigned int& width, unsigned int& height)
    {
        constexpr unsigned int THUMBNAIL_DIMENSION = 32;
        while ((std::max)(width, height) > THUMBNAIL_DIMENSION && (width > 1 || height > 1))
        {
            const unsigned int nextWidth = (std::max)(1u, (width + 1u) / 2u);
            const unsigned int nextHeight = (std::max)(1u, (height + 1u) / 2u);
            std::vector<std::uint8_t> reduced(static_cast<std::size_t>(nextWidth) * nextHeight * 4u);

            for (unsigned int y = 0; y < nextHeight; ++y)
            {
                for (unsigned int x = 0; x < nextWidth; ++x)
                {
                    unsigned int alpha = 0;
                    unsigned int weightedRed = 0;
                    unsigned int weightedGreen = 0;
                    unsigned int weightedBlue = 0;
                    unsigned int samples = 0;
                    for (unsigned int sampleY = y * 2u; sampleY < (std::min)(height, y * 2u + 2u); ++sampleY)
                    {
                        for (unsigned int sampleX = x * 2u; sampleX < (std::min)(width, x * 2u + 2u); ++sampleX)
                        {
                            const std::size_t source = (static_cast<std::size_t>(sampleY) * width + sampleX) * 4u;
                            const unsigned int sampleAlpha = rgba[source + 3u];
                            alpha += sampleAlpha;
                            weightedRed += rgba[source] * sampleAlpha;
                            weightedGreen += rgba[source + 1u] * sampleAlpha;
                            weightedBlue += rgba[source + 2u] * sampleAlpha;
                            ++samples;
                        }
                    }

                    const std::size_t target = (static_cast<std::size_t>(y) * nextWidth + x) * 4u;
                    reduced[target] = alpha ? static_cast<std::uint8_t>(weightedRed / alpha) : 0;
                    reduced[target + 1u] = alpha ? static_cast<std::uint8_t>(weightedGreen / alpha) : 0;
                    reduced[target + 2u] = alpha ? static_cast<std::uint8_t>(weightedBlue / alpha) : 0;
                    reduced[target + 3u] = static_cast<std::uint8_t>((alpha + samples / 2u) / samples);
                }
            }

            rgba.swap(reduced);
            width = nextWidth;
            height = nextHeight;
        }
    }

    bool ParseVtex(const std::vector<std::uint8_t>& data, VtexInfo& output)
    {
        output = {};

        if (data.size() < 16 || ReadU16(data, 0x04) != 12)
            return false;

        const std::uint32_t blockOffset = ReadU32(data, 0x08);
        const std::uint32_t blockCount = ReadU32(data, 0x0C);

        if (blockCount == 0 || blockCount > 64)
            return false;

        const std::size_t blockTable = static_cast<std::size_t>(blockOffset) + 8;

        std::size_t dataBlockOffset = 0;
        std::uint32_t dataBlockSize = 0;

        for (std::uint32_t i = 0; i < blockCount; ++i)
        {
            const std::size_t entry = blockTable + static_cast<std::size_t>(i) * 12;

            if (entry > data.size() || 12 > data.size() - entry)
                return false;

            const std::uint32_t type = ReadU32(data, entry);
            const std::uint32_t relativeOffset = ReadU32(data, entry + 4);
            const std::uint32_t size = ReadU32(data, entry + 8);

            if (type != RESOURCE_BLOCK_DATA)
                continue;

            dataBlockOffset = entry + 4 + static_cast<std::size_t>(relativeOffset);
            dataBlockSize = size;
            break;
        }

        if (!dataBlockOffset || !dataBlockSize || dataBlockOffset > data.size() || dataBlockSize > data.size() - dataBlockOffset)
            return false;

        if (40 > data.size() - dataBlockOffset || ReadU16(data, dataBlockOffset) != 1)
            return false;

        output.width = ReadU16(data, dataBlockOffset + 20);
        output.height = ReadU16(data, dataBlockOffset + 22);
        output.depth = ReadU16(data, dataBlockOffset + 24);
        output.format = data[dataBlockOffset + 26];
        output.mipLevels = data[dataBlockOffset + 27];

        if (!output.width || !output.height || !output.depth || !output.mipLevels)
            return false;

        output.dataOffset = dataBlockOffset + static_cast<std::size_t>(dataBlockSize);

        const std::uint32_t extraDataOffset = ReadU32(data, dataBlockOffset + 32);
        const std::uint32_t extraDataCount = ReadU32(data, dataBlockOffset + 36);

        if (extraDataCount > 64)
            return false;

        const std::size_t extraBase = dataBlockOffset + 32;

        if (extraBase > data.size() || extraDataOffset > data.size() - extraBase)
            return false;

        const std::size_t extraTable = extraBase + static_cast<std::size_t>(extraDataOffset);

        bool foundCompressedMipInfo = false;

        for (std::uint32_t i = 0; i < extraDataCount; ++i)
        {
            const std::size_t entry = extraTable + static_cast<std::size_t>(i) * 12;

            if (entry > data.size() || 12 > data.size() - entry)
                return false;

            if (ReadU32(data, entry) != VTEX_EXTRA_COMPRESSED_MIP_SIZE)
                continue;

            const std::uint32_t relativeOffset = ReadU32(data, entry + 4);

            if (entry + 4 > data.size() || relativeOffset > data.size() - (entry + 4))
                return false;

            const std::size_t payload = entry + 4 + static_cast<std::size_t>(relativeOffset);

            if (payload > data.size() || 12 > data.size() - payload)
                return false;

            const std::uint32_t compressed = ReadU32(data, payload);
            const std::uint32_t mipsOffset = ReadU32(data, payload + 4);
            const std::uint32_t mipCount = ReadU32(data, payload + 8);

            if ((compressed != 0 && compressed != 1) || mipCount != output.mipLevels || mipCount == 0)
                return false;

            const std::size_t mipBase = payload + 4;

            if (mipBase > data.size() || mipsOffset > data.size() - mipBase)
                return false;

            const std::size_t mipArray = mipBase + static_cast<std::size_t>(mipsOffset);
            const std::size_t mipArraySize = static_cast<std::size_t>(mipCount) * sizeof(std::uint32_t);

            if (mipArray > data.size() || mipArraySize > data.size() - mipArray)
                return false;

            output.compressedMips = compressed == 1;
            output.hasMipSizeTable = true;
            output.mipSizes.resize(mipCount);

            for (std::uint32_t mip = 0; mip < mipCount; ++mip)
                output.mipSizes[mip] = ReadU32(data, mipArray + static_cast<std::size_t>(mip) * sizeof(std::uint32_t));

            foundCompressedMipInfo = true;
            break;
        }

        if (!foundCompressedMipInfo)
        {
            output.compressedMips = false;
            output.hasMipSizeTable = false;
            output.mipSizes.resize(output.mipLevels);

            if (!IsEncodedVtexFormat(output.format))
            {
                for (std::uint32_t mip = 0; mip < output.mipLevels; ++mip)
                {
                    const unsigned int width =
                        (std::max)(1u, static_cast<unsigned int>(output.width) >> mip);
                    const unsigned int height =
                        (std::max)(1u, static_cast<unsigned int>(output.height) >> mip);
                    const unsigned int depth =
                        (std::max)(1u, static_cast<unsigned int>(output.depth) >> mip);

                    const std::size_t mipSize =
                        GetVtexMipDataSize(output.format, width, height, depth);

                    if (mipSize == 0 || mipSize > static_cast<std::size_t>(UINT_MAX))
                        return false;

                    output.mipSizes[mip] =
                        static_cast<std::uint32_t>(mipSize);
                }
            }
        }

        if (output.dataOffset > data.size())
            return false;

        if (IsEncodedVtexFormat(output.format))
            return output.dataOffset < data.size();

        const std::size_t availableData = data.size() - output.dataOffset;
        std::size_t totalStoredSize = 0;

        for (std::uint32_t mip = 0; mip < output.mipLevels; ++mip)
        {
            const unsigned int width =
                (std::max)(1u, static_cast<unsigned int>(output.width) >> mip);
            const unsigned int height =
                (std::max)(1u, static_cast<unsigned int>(output.height) >> mip);
            const unsigned int depth =
                (std::max)(1u, static_cast<unsigned int>(output.depth) >> mip);

            const std::size_t rawSize =
                GetVtexMipDataSize(output.format, width, height, depth);

            if (rawSize == 0)
                return false;

            std::size_t storedSize = rawSize;

            if (output.hasMipSizeTable && mip < output.mipSizes.size())
                storedSize = (std::min)(storedSize, static_cast<std::size_t>(output.mipSizes[mip]));

            if (totalStoredSize > availableData ||
                storedSize > availableData - totalStoredSize)
            {
                return false;
            }

            totalStoredSize += storedSize;
        }

        return true;
    }

    const SkinImages::Image* LoadSvg(const std::string& path)
    {
        if (path.empty() || !g_device || !g_rasteriseSvg)
            return nullptr;

        if (const auto it = g_images.find(path); it != g_images.end())
        {
            TouchMainImage(path);
            return &it->second;
        }

        if (g_failedImages.contains(path))
            return nullptr;

        std::vector<std::uint8_t> fileData;

        if (!ReadGameFile(path, fileData))
        {
            LogImageFailure(path,"read");
            g_failedImages.emplace(path);
            return nullptr;
        }

        std::string svgData;

        if (!ExtractSvgData(fileData, svgData))
        {
            g_failedImages.emplace(path);
            return nullptr;
        }

        if (svgData.size() > static_cast<std::size_t>(UINT_MAX))
        {
            g_failedImages.emplace(path);
            return nullptr;
        }

        CUtlBuffer outputBuffer(0, 0, 0);
        unsigned int width = 0;
        unsigned int height = 0;

        const bool rasterised = g_rasteriseSvg(
            svgData.data(),
            static_cast<unsigned int>(svgData.size()),
            &outputBuffer,
            &width,
            &height,
            SVG_RASTER_SCALE,
            nullptr
        );

        void* rgba = outputBuffer.DetachMemory();

        if (!rasterised || width == 0 || height == 0 || !rgba)
        {
            if (rgba && I::MemFree)
                I::MemFree(rgba);

            g_failedImages.emplace(path);
            return nullptr;
        }

        SkinImages::Image image{};
        const bool created = CreateTexture(rgba, width, height, image);

        I::MemFree(rgba);

        if (!created)
        {
            g_failedImages.emplace(path);
            return nullptr;
        }

        const auto [it, inserted] = g_images.emplace(path, image);

        if (!inserted && image.texture)
            image.texture->Release();

        TouchMainImage(path);

        return &it->second;
    }

    const SkinImages::Image* LoadVtexCached(
        const std::string& path,
        std::unordered_map<std::string, SkinImages::Image>& images,
        std::unordered_set<std::string>& failedImages,
        bool thumbnail = false)
    {
        if (path.empty() || !g_device)
            return nullptr;

        if (const auto it = images.find(path); it != images.end())
        {
            if (&images == &g_images)
                TouchMainImage(path);
            else if (thumbnail && &images == &g_stickerThumbnailImages)
                g_stickerThumbnailLastUse[path] = g_imageCacheFrame;
            return &it->second;
        }

        if (failedImages.contains(path))
            return nullptr;

        std::vector<std::uint8_t> fileData;

        if (!ReadGameFile(path, fileData))
        {
            std::printf("[ evo ] skin image unavailable: path=%s stage=read\n", path.c_str());
            failedImages.emplace(path);
            return nullptr;
        }

        VtexInfo info{};

        if (!ParseVtex(fileData, info) || info.depth != 1)
        {
            LogImageFailure(path,"vtex-parse");
            std::printf("[ evo ] skin image unavailable: path=%s stage=vtex-parse bytes=%zu\n",
                path.c_str(), fileData.size());
            failedImages.emplace(path);
            return nullptr;
        }

        SkinImages::Image image{};

        if (IsEncodedVtexFormat(info.format))
        {
            std::vector<std::uint8_t> rgba;
            unsigned int width = 0;
            unsigned int height = 0;

            if (!DecodeEncodedImage(
                    fileData.data() + info.dataOffset,
                    fileData.size() - info.dataOffset,
                    rgba,
                    width,
                    height))
            {
                LogImageFailure(path,"decode");
                std::printf("[ evo ] skin image unavailable: path=%s stage=decode format=%u wic=%s\n",
                    path.c_str(), info.format, g_wicFactory ? "ready" : "missing");
                failedImages.emplace(path);
                return nullptr;
            }

            if (thumbnail)
                DownsampleStickerThumbnail(rgba, width, height);

            if (!CreateTexture(rgba.data(), width, height, image))
            {
                LogImageFailure(path,"d3d-rgba");
                failedImages.emplace(path);
                return nullptr;
            }
        }
        else
        {
            const DXGI_FORMAT dxgiFormat = GetVtexDxgiFormat(info.format);

            if (dxgiFormat == DXGI_FORMAT_UNKNOWN)
            {
                LogImageFailure(path,"unsupported-format");
                std::printf("[ evo ] skin image unavailable: path=%s stage=unsupported-format format=%u\n",
                    path.c_str(), info.format);
                failedImages.emplace(path);
                return nullptr;
            }

            std::uint32_t selectedMip = 0;

            while (selectedMip + 1 < info.mipLevels)
            {
                const std::uint32_t nextHeight =
                    (std::max)(
                        1u,
                        static_cast<unsigned int>(info.height) >>
                            (selectedMip + 1));

                const std::uint32_t nextWidth =
                    (std::max)(1u, static_cast<unsigned int>(info.width) >> (selectedMip + 1));
                const std::uint32_t nextDimension = thumbnail ? (std::max)(nextWidth, nextHeight) : nextHeight;
                if (nextDimension < (thumbnail ? 32u : 128u))
                    break;

                ++selectedMip;
            }

            const unsigned int width =
                (std::max)(
                    1u,
                    static_cast<unsigned int>(info.width) >> selectedMip);

            const unsigned int height =
                (std::max)(
                    1u,
                    static_cast<unsigned int>(info.height) >> selectedMip);

            const unsigned int depth =
                (std::max)(
                    1u,
                    static_cast<unsigned int>(info.depth) >> selectedMip);

            const std::size_t decodedSize =
                GetVtexMipDataSize(info.format, width, height, depth);

            if (decodedSize == 0)
            {
                failedImages.emplace(path);
                return nullptr;
            }

            std::size_t sourceOffset = info.dataOffset;

            for (int mip = static_cast<int>(info.mipLevels) - 1;
                 mip > static_cast<int>(selectedMip);
                 --mip)
            {
                const unsigned int mipWidth =
                    (std::max)(
                        1u,
                        static_cast<unsigned int>(info.width) >>
                            static_cast<unsigned int>(mip));

                const unsigned int mipHeight =
                    (std::max)(
                        1u,
                        static_cast<unsigned int>(info.height) >>
                            static_cast<unsigned int>(mip));

                const unsigned int mipDepth =
                    (std::max)(
                        1u,
                        static_cast<unsigned int>(info.depth) >>
                            static_cast<unsigned int>(mip));

                const std::size_t rawSize =
                    GetVtexMipDataSize(
                        info.format,
                        mipWidth,
                        mipHeight,
                        mipDepth);

                if (rawSize == 0)
                {
                    failedImages.emplace(path);
                    return nullptr;
                }

                std::size_t storedSize = rawSize;

                if (info.hasMipSizeTable &&
                    static_cast<std::size_t>(mip) < info.mipSizes.size())
                {
                    storedSize =
                        (std::min)(
                            storedSize,
                            static_cast<std::size_t>(
                                info.mipSizes[
                                    static_cast<std::size_t>(mip)]));
                }

                if (sourceOffset > fileData.size() ||
                    storedSize > fileData.size() - sourceOffset)
                {
                    failedImages.emplace(path);
                    return nullptr;
                }

                sourceOffset += storedSize;
            }

            std::size_t sourceSize = decodedSize;

            if (info.hasMipSizeTable &&
                selectedMip < info.mipSizes.size())
            {
                sourceSize =
                    (std::min)(
                        sourceSize,
                        static_cast<std::size_t>(
                            info.mipSizes[selectedMip]));
            }

            if (sourceOffset > fileData.size() ||
                sourceSize > fileData.size() - sourceOffset)
            {
                failedImages.emplace(path);
                return nullptr;
            }

            std::vector<std::uint8_t> textureData(decodedSize);

            if (info.compressedMips && sourceSize < decodedSize)
            {
                if (DecompressLz4(
                        fileData.data() + sourceOffset,
                        sourceSize,
                        textureData.data(),
                        textureData.size()) !=
                    static_cast<int>(decodedSize))
                {
                    LogImageFailure(path,"mip-decompress");
                    failedImages.emplace(path);
                    return nullptr;
                }
            }
            else
            {
                if (sourceSize < decodedSize)
                {
                    failedImages.emplace(path);
                    return nullptr;
                }

                std::memcpy(
                    textureData.data(),
                    fileData.data() + sourceOffset,
                    decodedSize);
            }

            const unsigned int rowPitch =
                GetVtexRowPitch(info.format, width);

            if (!CreateNativeTexture(
                    textureData.data(),
                    width,
                    height,
                    dxgiFormat,
                    rowPitch,
                    image))
            {
                LogImageFailure(path,"d3d-native");
                std::printf("[ evo ] skin image unavailable: path=%s stage=d3d-texture format=%u size=%ux%u\n",
                    path.c_str(), info.format, width, height);
                failedImages.emplace(path);
                return nullptr;
            }
        }

        const auto [it, inserted] =
            images.emplace(path, image);

        if (!inserted && image.texture)
            image.texture->Release();

        if (&images == &g_images)
            TouchMainImage(path);
        else if (thumbnail && &images == &g_stickerThumbnailImages)
            g_stickerThumbnailLastUse[path] = g_imageCacheFrame;

        return &it->second;
    }

    const SkinImages::Image* LoadVtex(const std::string& path)
    {
        return LoadVtexCached(path, g_images, g_failedImages);
    }

}

bool SkinImages::Initialize(ID3D11Device* device)
{
    auto logImages = [](const char* line)
    {
        EvoLog::File(CRYPT("evo_images.log"), "%s", line);
    };

    if (!device || !I::FileSystem || !I::ConstructUtlBuffer || !I::DetachUtlBufferMemory || !I::MemFree)
    {
        logImages("[evo-images] init FAILED: device/filesystem/membind missing");
        return false;
    }

    if (g_device && g_rasteriseSvg)
        return true;

    Shutdown();

    if (!Sigs::IsFeatureAlive("panorama_image"))
    {
        logImages("[evo-images] init FAILED: panorama_image feature off (RasteriseSvg unhealthy)");
        return false;
    }

    g_rasteriseSvg = Sigs::GetAs<RasteriseSvgFn>("RasteriseSvg");

    if (!g_rasteriseSvg)
    {
        logImages("[evo-images] init FAILED: RasteriseSvg null");
        return false;
    }

    const HRESULT comResult =
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    if (SUCCEEDED(comResult))
        g_comInitialized = true;

    const HRESULT wicResult = CoCreateInstance(
        CLSID_WICImagingFactory,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&g_wicFactory));

    if (FAILED(wicResult) || !g_wicFactory)
        std::printf("[ evo ] skin image WIC decoder unavailable: HRESULT=0x%08lX\n",
            static_cast<unsigned long>(wicResult));

    g_device = device;
    g_device->AddRef();

    EvoLog::File(CRYPT("evo_images.log"), "[evo-images] init OK: rasterise=%p wic=%p",
        reinterpret_cast<void*>(g_rasteriseSvg), g_wicFactory);

    return true;
}

void SkinImages::Shutdown()
{
    for (auto& [path, image] : g_images)
    {
        if (image.texture)
            image.texture->Release();
    }

    for (auto& [path, image] : g_stickerImages)
    {
        if (image.texture)
            image.texture->Release();
    }

    for (auto& [path, image] : g_stickerThumbnailImages)
    {
        if (image.texture)
            image.texture->Release();
    }

    g_images.clear();
    g_failedImages.clear();
    g_imageLastUse.clear();
    g_imageCacheFrame = 0;
    g_stickerImages.clear();
    g_failedStickerImages.clear();
    g_stickerThumbnailImages.clear();
    g_failedStickerThumbnailImages.clear();
    g_stickerThumbnailLastUse.clear();
    g_stickerResolvedPaths.clear();

    if (g_wicFactory)
    {
        g_wicFactory->Release();
        g_wicFactory = nullptr;
    }

    if (g_comInitialized)
    {
        CoUninitialize();
        g_comInitialized = false;
    }

    if (g_device)
    {
        g_device->Release();
        g_device = nullptr;
    }

    g_rasteriseSvg = nullptr;
}

void SkinImages::BeginItemImageFrame()
{
    ++g_imageCacheFrame;

    // cap thumbnails separately: unlike the virtualized full-size sticker
    // window, thumbnail lookups used to retain every image visited while scrolling.
    std::size_t thumbnailBytes = 0;
    for (const auto& [path, image] : g_stickerThumbnailImages)
        thumbnailBytes += EstimateImageBytes(image);

    if (thumbnailBytes > STICKER_THUMBNAIL_CACHE_LIMIT_BYTES)
    {
        std::vector<std::pair<std::uint64_t, std::string>> oldest;
        oldest.reserve(g_stickerThumbnailImages.size());
        for (const auto& [path, image] : g_stickerThumbnailImages)
        {
            const auto lastUse = g_stickerThumbnailLastUse.find(path);
            oldest.emplace_back(lastUse == g_stickerThumbnailLastUse.end() ? 0 : lastUse->second, path);
        }
        std::sort(oldest.begin(), oldest.end(), [](const auto& a, const auto& b)
        {
            return a.first < b.first;
        });

        // this runs before the menu builds the current frame's draw list, so
        // old texture handles are no longer referenced by in-flight UI draws.
        for (const auto& [lastUse, path] : oldest)
        {
            (void)lastUse;
            const auto it = g_stickerThumbnailImages.find(path);
            if (it == g_stickerThumbnailImages.end())
                continue;

            thumbnailBytes -= EstimateImageBytes(it->second);
            if (it->second.texture)
                it->second.texture->Release();
            g_stickerThumbnailLastUse.erase(path);
            g_stickerThumbnailImages.erase(it);
            if (thumbnailBytes <= STICKER_THUMBNAIL_CACHE_TARGET_BYTES)
                break;
        }
    }

    std::size_t cachedBytes = 0;
    for (const auto& [path, image] : g_images)
        cachedBytes += EstimateImageBytes(image);

    if (cachedBytes <= ITEM_IMAGE_CACHE_LIMIT_BYTES)
        return;

    std::vector<std::pair<std::uint64_t, std::string>> oldest;
    oldest.reserve(g_images.size());
    for (const auto& [path, image] : g_images)
    {
        const auto lastUse = g_imageLastUse.find(path);
        oldest.emplace_back(lastUse == g_imageLastUse.end() ? 0 : lastUse->second, path);
    }
    std::sort(oldest.begin(), oldest.end(), [](const auto& a, const auto& b)
    {
        return a.first < b.first;
    });

    // the menu's previous frame has already been submitted, so releasing these
    // old textures here cannot invalidate draw commands currently in flight.
    for (const auto& [lastUse, path] : oldest)
    {
        (void)lastUse;
        const auto it = g_images.find(path);
        if (it == g_images.end())
            continue;

        cachedBytes -= EstimateImageBytes(it->second);
        if (it->second.texture)
            it->second.texture->Release();
        g_imageLastUse.erase(path);
        g_images.erase(it);

        if (cachedBytes <= ITEM_IMAGE_CACHE_TARGET_BYTES)
            break;
    }
}

const SkinImages::Image* SkinImages::GetItemIcon(const ItemDefinitionInfo& item)
{
    if (!g_device || !g_rasteriseSvg)
        return nullptr;

    const std::string path = BuildEquipmentIconPath(item);
    return path.empty() ? nullptr : LoadSvg(path);
}

const SkinImages::Image* SkinImages::GetPaintKitImage(const ItemDefinitionInfo& item, const PaintKitInfo& paintKit, float wear)
{
    if (paintKit.id == 0)
        return GetItemIcon(item);

    const std::string path = BuildPaintKitImagePath(item, paintKit, wear);

    if (path.empty())
        return nullptr;

    if (const Image* image = LoadVtex(path))
        return image;

    // not every legacy/special paint has all three wear images. The light
    // thumbnail is the compatible fallback and also preserves visibility.
    if (std::strcmp(GetWearImageTier(wear), "light") != 0)
    {
        const std::string fallbackPath = BuildPaintKitImagePath(item, paintKit, 0.0f);
        return fallbackPath.empty() ? nullptr : LoadVtex(fallbackPath);
    }

    return nullptr;
}

const SkinImages::Image* SkinImages::GetModelPreview(const ItemDefinitionInfo& item)
{
    if (item.isAgent)
    {
        const std::string path = BuildAgentImagePath(item);
        return path.empty() ? nullptr : LoadVtex(path);
    }

    if (item.isWeapon || item.isKnife)
    {
        const std::string path = BuildBaseWeaponImagePath(item);

        if (!path.empty())
        {
            if (const Image* image = LoadVtex(path))
                return image;
        }

        if (item.isWeapon)
            return GetItemIcon(item);
    }

    if (!item.isKnife && !item.isGlove)
        return GetItemIcon(item);

    const int paintKitId = item.isKnife
        ? GetKnifePreviewPaintKitId(item.definitionIndex)
        : GetGlovePreviewPaintKitId(item.definitionIndex);
    if (paintKitId <= 0)
        return GetItemIcon(item);

    const PaintKitInfo* paintKit = Skins::g_ItemSchema.GetPaintKit(paintKitId);
    return paintKit ? GetPaintKitImage(item, *paintKit) : GetItemIcon(item);
}

void SkinImages::UpdateStickerCache(
    const std::vector<const StickerKitInfo*>& stickers,
    const std::vector<const StickerKitInfo*>& pinnedStickers)
{
    std::vector<std::string> orderedPaths;
    orderedPaths.reserve(stickers.size() + pinnedStickers.size());

    std::unordered_set<std::string> keep;
    keep.reserve(stickers.size() + pinnedStickers.size());

    const auto appendPath = [&](const StickerKitInfo* sticker)
    {
        if (!sticker)
            return;

        std::string path = ResolveStickerImagePath(*sticker);

        if (!path.empty() && keep.emplace(path).second)
            orderedPaths.emplace_back(std::move(path));
    };

    // keep selected weapon-preview stickers resident while the browser scrolls
    // its virtualized list. Load these first so newly selected stickers appear
    // in the preview immediately.
    for (const StickerKitInfo* sticker : pinnedStickers)
        appendPath(sticker);
    for (const StickerKitInfo* sticker : stickers)
        appendPath(sticker);

    for (auto it = g_stickerImages.begin(); it != g_stickerImages.end();)
    {
        if (keep.contains(it->first))
        {
            ++it;
            continue;
        }

        if (it->second.texture)
            it->second.texture->Release();

        it = g_stickerImages.erase(it);
    }

    for (auto it = g_stickerThumbnailImages.begin(); it != g_stickerThumbnailImages.end();)
    {
        if (keep.contains(it->first))
        {
            ++it;
            continue;
        }

        if (it->second.texture)
            it->second.texture->Release();

        it = g_stickerThumbnailImages.erase(it);
    }

    std::size_t loadAttempts = 0;

    for (const std::string& path : orderedPaths)
    {
        if (g_stickerImages.contains(path) || g_failedStickerImages.contains(path))
            continue;

        LoadVtexCached(path, g_stickerImages, g_failedStickerImages);

        if (++loadAttempts >= STICKER_LOAD_BUDGET_PER_FRAME)
            break;
    }
}

void SkinImages::ClearStickerCache()
{
    for (auto& [path, image] : g_stickerImages)
    {
        if (image.texture)
            image.texture->Release();
    }

    for (auto& [path, image] : g_stickerThumbnailImages)
    {
        if (image.texture)
            image.texture->Release();
    }

    g_stickerImages.clear();
    g_stickerThumbnailImages.clear();
    g_stickerThumbnailLastUse.clear();
}

const SkinImages::Image* SkinImages::GetStickerImage(const StickerKitInfo& sticker)
{
    const std::string& path = ResolveStickerImagePath(sticker);

    if (path.empty())
        return nullptr;

    const auto it = g_stickerImages.find(path);
    if (it != g_stickerImages.end())
        return &it->second;

    // preview slots can request a selected sticker that is no longer in the
    // browser's visible virtualized window. Load it on demand for the preview.
    return LoadVtexCached(path, g_stickerImages, g_failedStickerImages);
}

const SkinImages::Image* SkinImages::GetStickerThumbnailImage(const StickerKitInfo& sticker)
{
    const std::string& path = ResolveStickerImagePath(sticker);

    if (path.empty())
        return nullptr;

    return LoadVtexCached(path, g_stickerThumbnailImages, g_failedStickerThumbnailImages, true);
}

