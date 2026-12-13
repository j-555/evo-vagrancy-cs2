#include "item_schema.h"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cstdio>
#include <cstring>
#include "../../utils/crypto/strcrypt.h"
#include <string_view>
#include <utility>
#include <vector>
#include <excpt.h>

#include "../../interfaces/interfaces.h"


namespace
{
    constexpr int MAX_REASONABLE_ITEM_DEFINITIONS = 10000;
    constexpr int MAX_REASONABLE_PAINT_KITS = 10000;
    constexpr std::uint64_t MAX_ITEMS_GAME_FILE_SIZE = 64ULL * 1024ULL * 1024ULL;

    bool TryCopyGameString(const char* source, char* destination, std::size_t capacity)
    {
        if (!destination || capacity == 0)
            return false;

        destination[0] = '\0';

        if (!source)
            return true;

        __try
        {
            for (std::size_t i = 0; i + 1 < capacity; ++i)
            {
                const char c = source[i];
                destination[i] = c;

                if (c == '\0')
                    return true;
            }

            destination[capacity - 1] = '\0';
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            destination[0] = '\0';
            return false;
        }
    }

    bool TryReadGameString(const char* source, std::string& output)
    {
        char buffer[2048]{};

        if (!TryCopyGameString(source, buffer, sizeof(buffer)))
        {
            output.clear();
            return false;
        }

        output.assign(buffer);
        return true;
    }

    struct ItemDefinitionSnapshot
    {
        std::uint16_t definitionIndex = 0;
        const char* itemBaseName = nullptr;
        const char* itemTypeName = nullptr;
        const char* modelName = nullptr;
        const char* simpleWeaponName = nullptr;
        const char* weaponName = nullptr;
        const char* itemName = nullptr;
        bool isKnife = false;
        bool isGlove = false;
        bool isAgent = false;
    };

    bool TryReadItemDefinition(CEconItemDefinition* definition, ItemDefinitionSnapshot& snapshot)
    {
        if (!definition)
            return false;

        __try
        {
            snapshot.definitionIndex = definition->m_DefinitionIndex;
            snapshot.itemBaseName = definition->m_ItemBaseName;
            snapshot.itemTypeName = definition->m_ItemTypeName;
            snapshot.modelName = definition->GetModelName();
            snapshot.simpleWeaponName = definition->GetSimpleWeaponName();
            snapshot.weaponName = definition->GetWeaponName();
            snapshot.itemName = definition->GetItemName();
            snapshot.isKnife = definition->IsKnife(false);
            snapshot.isGlove = definition->IsGlove(false);
            snapshot.isAgent = definition->IsAgent();
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    struct PaintKitSnapshot
    {
        int id = 0;
        int rarity = 0;
        const char* name = nullptr;
        const char* descriptionTag = nullptr;
        bool usesOldModel = false;
    };

    bool TryReadPaintKit(CPaintKit* paintKit, PaintKitSnapshot& snapshot)
    {
        if (!paintKit)
            return false;

        __try
        {
            snapshot.id = paintKit->m_ID;
            snapshot.rarity = paintKit->m_Rarity;
            snapshot.name = paintKit->m_Name;
            snapshot.descriptionTag = paintKit->m_DescriptionTag;
            snapshot.usesOldModel = paintKit->UsesOldModel();
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool IsReasonableMap(int count, const void* elements, int maxCount)
    {
        return count > 0 && count <= maxCount && elements;
    }

    bool IsNormalWeaponType(std::string_view typeName)
    {
        return
            typeName.find("Pistol") != std::string_view::npos ||
            typeName.find("Rifle") != std::string_view::npos ||
            typeName.find("SMG") != std::string_view::npos ||
            typeName.find("Sniper") != std::string_view::npos ||
            typeName.find("Shotgun") != std::string_view::npos ||
            typeName.find("Machine") != std::string_view::npos ||
            typeName.find("SubMachinegun") != std::string_view::npos;
    }

    std::string LocalizeToken(const std::string& token)
    {
        if (!I::Localize || token.empty())
            return {};

        const char* lookup = token.c_str();

        if (*lookup == '#')
            ++lookup;

        const char* localized = I::Localize->FindSafe(lookup);
        std::string localizedText;

        if (!TryReadGameString(localized, localizedText) || localizedText.empty())
            return {};

        if (localizedText == lookup || localizedText == token)
            return {};

        return localizedText;
    }

    std::string HumanizeName(std::string value)
    {
        for (char& c : value)
        {
            if (c == '_' || c == '-')
                c = ' ';
        }

        bool upperNext = true;

        for (char& c : value)
        {
            if (c == ' ')
            {
                upperNext = true;
                continue;
            }

            if (upperNext)
            {
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                upperNext = false;
            }
        }

        return value.empty() ? std::string("Unknown") : value;
    }

    std::string LowercaseAscii(std::string value)
    {
        std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c)
        {
            return static_cast<char>(std::tolower(c));
        });

        return value;
    }

    bool GameModelExists(const std::string& modelName)
    {
        if (!I::FileSystem || modelName.empty())
            return false;

        std::string compiledPath = modelName;
        compiledPath += "_c";
        return I::FileSystem->Exists(compiledPath.c_str(), "GAME");
    }

    std::string GetAgentName(const std::string& itemName)
    {
        constexpr const char* CUSTOMPLAYER_PREFIX = "customplayer_";

        if (itemName.rfind(CUSTOMPLAYER_PREFIX, 0) != 0)
            return {};

        return itemName.substr(std::strlen(CUSTOMPLAYER_PREFIX));
    }

    std::string GetAgentFamilyName(const std::string& itemName, const std::string& fallbackModelName)
    {
        static constexpr const char* families[] =
        {
            "tm_jungle_raider", "tm_phoenix_heavy", "tm_professional", "tm_separatist",
            "tm_anarchist", "tm_jumpsuit", "tm_phoenix", "tm_balkan", "tm_pirate", "tm_leet",
            "ctm_gendarmerie", "ctm_heavy", "ctm_diver", "ctm_gign", "ctm_gsg9",
            "ctm_swat", "ctm_sas", "ctm_st6", "ctm_fbi", "ctm_idf"
        };

        const std::string agentName = GetAgentName(itemName);

        for (const char* family : families)
        {
            const std::size_t length = std::strlen(family);

            if (agentName.compare(0, length, family) == 0)
                return family;
        }

        const std::size_t lastSlash = fallbackModelName.find_last_of("/\\");

        if (lastSlash != std::string::npos && lastSlash > 0)
        {
            const std::size_t parentSlash = fallbackModelName.find_last_of("/\\", lastSlash - 1);
            const std::size_t begin = parentSlash == std::string::npos ? 0 : parentSlash + 1;

            if (lastSlash > begin)
            {
                const std::string family = fallbackModelName.substr(begin, lastSlash - begin);

                if (family.rfind("tm_", 0) == 0 || family.rfind("ctm_", 0) == 0)
                    return family;
            }
        }

        return {};
    }

    std::string GetModelStem(const std::string& modelName)
    {
        if (modelName.empty())
            return {};

        const std::size_t slash = modelName.find_last_of("/\\");
        const std::size_t begin = slash == std::string::npos ? 0 : slash + 1;
        std::string stem = modelName.substr(begin);

        constexpr const char* extension = ".vmdl";
        constexpr std::size_t extensionLength = 5;

        if (stem.size() >= extensionLength && stem.compare(stem.size() - extensionLength, extensionLength, extension) == 0)
            stem.resize(stem.size() - extensionLength);

        return LowercaseAscii(std::move(stem));
    }

    bool IsDefaultAgentEntry(const std::string& displayName, const std::string& itemName)
    {
        if (itemName == "customplayer_t_map_based" || itemName == "customplayer_ct_map_based")
            return true;

        const std::string name = LowercaseAscii(displayName);
        return name == "default t agent" || name == "default ct agent" || name == "default agent";
    }

    struct AgentModelResolution
    {
        std::string modelName;
        bool usable = false;
    };

    AgentModelResolution ResolveAgentModel(const std::string& itemName, const std::string& fallbackModelName, const std::string& displayName)
    {
        AgentModelResolution result;
        const std::string agentName = GetAgentName(itemName);

        if (agentName.empty())
        {
            if (GameModelExists(fallbackModelName))
            {
                result.modelName = fallbackModelName;
                result.usable = true;
            }

            return result;
        }

        // if the schema already points at this exact agent model, trust it first.
        if (GameModelExists(fallbackModelName) && GetModelStem(fallbackModelName) == LowercaseAscii(agentName))
        {
            result.modelName = fallbackModelName;
            result.usable = true;
            return result;
        }

        const std::string family = GetAgentFamilyName(itemName, fallbackModelName);

        if (!family.empty())
        {
            // only models under agents/models are valid player-agent world models.
            // legacy assets under characters/models can exist and even report as the
            // active model after SetModel(), while rendering the engine ERROR model.
            std::string agentModel = "agents/models/";
            agentModel.reserve(agentModel.size() + family.size() + agentName.size() + 7);
            agentModel += family;
            agentModel += "/";
            agentModel += agentName;
            agentModel += ".vmdl";

            if (GameModelExists(agentModel))
            {
                result.modelName = std::move(agentModel);
                result.usable = true;
                return result;
            }
        }

        // Paid/named agents already worked using their schema model. Keep that behaviour.
        // for legacy "Default T/CT Agent" definitions, never fall back to a generic faction
        // model such as tm_phoenix.vmdl, because that is what made dozens of distinct cards
        // all apply the same appearance.
        if (!IsDefaultAgentEntry(displayName, itemName) && GameModelExists(fallbackModelName))
        {
            result.modelName = fallbackModelName;
            result.usable = true;
        }

        return result;
    }

    bool ReadGameTextFile(const char* path, std::string& output)
    {
        output.clear();

        if (!I::FileSystem || !path || !*path)
            return false;

        void* handle = I::FileSystem->Open(path, "r", "GAME");

        if (!handle)
            return false;

        std::uint64_t size = I::FileSystem->Size(handle);

        // VPK-backed files may report a zero size from Size(handle). Derive it
        // from the handle position instead, then rewind before reading.
        if (size == 0)
        {
            I::FileSystem->Seek(handle, 0, 2);
            size = I::FileSystem->Tell(handle);
            I::FileSystem->Seek(handle, 0, 0);
        }

        if (size == 0 || size > MAX_ITEMS_GAME_FILE_SIZE)
        {
            I::FileSystem->Close(handle);
            return false;
        }

        output.resize(static_cast<std::size_t>(size));
        const int readResult = I::FileSystem->Read(
            output.data(), static_cast<int>(size), handle);
        I::FileSystem->Close(handle);

        if (readResult != static_cast<int>(size))
        {
            output.clear();
            return false;
        }

        return true;
    }

    class KeyValuesTokenizer
    {
    public:
        explicit KeyValuesTokenizer(std::string_view input) : m_input(input) {}

        bool Next(std::string& token)
        {
            token.clear();
            SkipWhitespaceAndComments();

            if (m_position >= m_input.size())
                return false;

            const char c = m_input[m_position];

            if (c == '{' || c == '}')
            {
                token.assign(1, c);
                ++m_position;
                return true;
            }

            if (c == '"')
            {
                ++m_position;

                while (m_position < m_input.size())
                {
                    const char current = m_input[m_position++];

                    if (current == '"')
                        return true;

                    if (current == '\\' && m_position < m_input.size())
                    {
                        const char escaped = m_input[m_position++];

                        switch (escaped)
                        {
                        case 'n': token.push_back('\n'); break;
                        case 'r': token.push_back('\r'); break;
                        case 't': token.push_back('\t'); break;
                        default: token.push_back(escaped); break;
                        }

                        continue;
                    }

                    token.push_back(current);
                }

                return !token.empty();
            }

            const std::size_t start = m_position;

            while (m_position < m_input.size())
            {
                const char current = m_input[m_position];

                if (std::isspace(static_cast<unsigned char>(current)) || current == '{' || current == '}')
                    break;

                ++m_position;
            }

            if (m_position == start)
                return false;

            token.assign(m_input.substr(start, m_position - start));
            return true;
        }

    private:
        void SkipWhitespaceAndComments()
        {
            while (m_position < m_input.size())
            {
                while (m_position < m_input.size() && std::isspace(static_cast<unsigned char>(m_input[m_position])))
                    ++m_position;

                if (m_position + 1 >= m_input.size() || m_input[m_position] != '/')
                    return;

                if (m_input[m_position + 1] == '/')
                {
                    m_position += 2;

                    while (m_position < m_input.size() && m_input[m_position] != '\n')
                        ++m_position;

                    continue;
                }

                if (m_input[m_position + 1] == '*')
                {
                    m_position += 2;

                    while (m_position + 1 < m_input.size() &&
                        !(m_input[m_position] == '*' && m_input[m_position + 1] == '/'))
                    {
                        ++m_position;
                    }

                    if (m_position + 1 < m_input.size())
                        m_position += 2;

                    continue;
                }

                return;
            }
        }

        std::string_view m_input;
        std::size_t m_position = 0;
    };

    int ParseInt(const std::string& value)
    {
        int result = 0;
        const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), result);
        return error == std::errc{} && end == value.data() + value.size() ? result : 0;
    }
}

bool ItemSchema::Initialize()
{
    if (m_initialized)
        return true;

    Reset();

    m_source2Client = I::Source2Client;

    if (!m_source2Client || !I::FileSystem)
    {
        std::printf("[ evo ] item schema missing Source2Client or FileSystem\n");
        return false;
    }

    m_itemSystem = m_source2Client->GetEconItemSystem();

    if (!m_itemSystem)
    {
        std::printf("[ evo ] econ item system was not found\n");
        Reset();
        return false;
    }

    m_schema = m_itemSystem->GetEconItemSchema();

    if (!m_schema)
    {
        std::printf("[ evo ] econ item schema was not found\n");
        Reset();
        return false;
    }

    auto& itemDefinitions = m_schema->GetSortedItemDefinitionMap();
    auto& paintKits = m_schema->GetPaintKits();

    if (!IsReasonableMap(itemDefinitions.Count(), itemDefinitions.m_Elements, MAX_REASONABLE_ITEM_DEFINITIONS) ||
        !IsReasonableMap(paintKits.Count(), paintKits.m_Elements, MAX_REASONABLE_PAINT_KITS))
    {
        std::printf("[ evo ] invalid econ maps: items=%d/%p paintKits=%d/%p\n",
            itemDefinitions.Count(), itemDefinitions.m_Elements,
            paintKits.Count(), paintKits.m_Elements);
        Reset();
        return false;
    }

    if (!BuildItemList() || !BuildPaintKitList())
    {
        std::printf("[ evo ] failed to build item lists: items=%zu paintKits=%zu\n",
            m_items.size(), m_paintKits.size());
        Reset();
        return false;
    }

    // the current game update moved the schema's paint-kit map. Keep using it
    // when it is healthy, but rebuild from shipped items_game data if it only
    // exposes the small unrelated map now sitting at the old offset.
    if (m_paintKits.size() < 500)
        BuildPaintKitListFromItemsGame();

    BuildPaintKitCollectionList();
    BuildStickerKitList();

    std::sort(m_items.begin(), m_items.end(), [](const ItemDefinitionInfo& a, const ItemDefinitionInfo& b)
    {
        return a.definitionIndex < b.definitionIndex;
    });

    std::sort(m_paintKits.begin(), m_paintKits.end(), [](const PaintKitInfo& a, const PaintKitInfo& b)
    {
        return a.id < b.id;
    });

    std::sort(m_stickerKits.begin(), m_stickerKits.end(), [](const StickerKitInfo& a, const StickerKitInfo& b)
    {
        return a.id < b.id;
    });

    // one-shot update-day diagnostic: proves whether the econ maps + names +
    // vtex probes are healthy on the running build. Small file, written once.
    WriteItemsDiag();

    m_initialized = true;
    return true;
}

// POD-only locals: runs under __try without C2712.
void ItemSchema::WriteItemsDiag()
{
    __try
    {
        char temp[MAX_PATH]{};
        if (!GetTempPathA(MAX_PATH, temp))
            return;
        char logPath[MAX_PATH * 2]{};
        if (sprintf_s(logPath, "%s%s", temp, CRYPT("evo_items_diag.log")) < 0)
            return;
        FILE* log = nullptr;
        if (fopen_s(&log, logPath, "w") != 0 || !log)
            return;
        int minId = INT_MAX, maxId = 0;
        for (const auto& kit : m_paintKits)
        {
            if (kit.id < minId)
                minId = kit.id;
            if (kit.id > maxId)
                maxId = kit.id;
        }
        std::fprintf(log, "items=%zu paintKits=%zu kitIds=[%d..%d]\n",
            m_items.size(), m_paintKits.size(), minId, maxId);
        std::fprintf(log, "hasKit180=%d hasKit10006=%d\n",
            GetPaintKit(180) ? 1 : 0, GetPaintKit(10006) ? 1 : 0);
        const std::uint16_t defs[] = { 7, 500, 5027 };
        for (unsigned d = 0; d < 3; ++d)
        {
            const auto* item = GetItem(defs[d]);
            std::fprintf(log, "def=%u item=%s type=%s model=%s\n", defs[d],
                item ? item->itemName.c_str() : "<missing>",
                item ? item->typeName.c_str() : "-",
                item ? item->schemaModelName.c_str() : "-");
        }
        const auto* akKits = GetPaintKitsForItem(7);
        std::fprintf(log, "akFinishes=%zu\n", akKits ? akKits->size() : 0);
        const char* probes[] = {
            "panorama/images/econ/default_generated/weapon_ak47_cu_fireserpent_ak47_bravo_light_png.vtex_c",
            "panorama/images/econ/default_generated/studded_bloodhound_gloves_bloodhound_black_silver_light_png.vtex_c",
        };
        for (unsigned p = 0; p < 2; ++p)
            std::fprintf(log, "exists(%s)=%d\n", probes[p],
                (I::FileSystem && I::FileSystem->Exists(probes[p], "GAME")) ? 1 : 0);
        std::fclose(log);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

void ItemSchema::Reset()
{
    m_initialized = false;

    m_source2Client = nullptr;
    m_itemSystem = nullptr;
    m_schema = nullptr;

    m_items.clear();
    m_paintKits.clear();
    m_stickerKits.clear();
    m_itemPaintKits.clear();
}

bool ItemSchema::BuildItemList()
{
    if (!m_schema)
        return false;

    auto& map = m_schema->GetSortedItemDefinitionMap();

    if (!IsReasonableMap(map.Count(), map.m_Elements, MAX_REASONABLE_ITEM_DEFINITIONS))
        return false;

    m_items.reserve(map.Count());

    for (int i = 0; i < map.Count(); ++i)
    {
        const auto& node = map.Element(i);
        CEconItemDefinition* definition = node.m_Value;
        ItemDefinitionSnapshot snapshot{};

        if (!TryReadItemDefinition(definition, snapshot) || snapshot.definitionIndex == 0)
            continue;

        ItemDefinitionInfo info;
        info.definitionIndex = snapshot.definitionIndex;

        if (!TryReadGameString(snapshot.itemBaseName, info.baseName) ||
            !TryReadGameString(snapshot.itemTypeName, info.typeName) ||
            !TryReadGameString(snapshot.modelName, info.schemaModelName) ||
            !TryReadGameString(snapshot.simpleWeaponName, info.simpleWeaponName) ||
            !TryReadGameString(snapshot.weaponName, info.weaponName) ||
            !TryReadGameString(snapshot.itemName, info.itemName))
        {
            continue;
        }

        info.modelName = info.schemaModelName;
        info.displayName = LocalizeToken(info.baseName);

        info.isKnife = snapshot.isKnife;
        info.isGlove = snapshot.isGlove;
        info.isAgent = snapshot.isAgent;

        if (info.isAgent)
        {
            const AgentModelResolution resolution = ResolveAgentModel(info.itemName, info.schemaModelName, info.displayName);
            info.modelName = resolution.modelName;
            info.hasUsableAgentModel = resolution.usable;
            info.isTerroristAgent = info.itemName.rfind("customplayer_tm_", 0) == 0 || info.itemName == "customplayer_t_map_based" || info.modelName.find("/tm_") != std::string::npos;
            info.isCounterTerroristAgent = info.itemName.rfind("customplayer_ctm_", 0) == 0 || info.itemName == "customplayer_ct_map_based" || info.modelName.find("/ctm_") != std::string::npos;
        }

        info.isWeapon =
            !info.isKnife &&
            !info.isGlove &&
            !info.isAgent &&
            snapshot.definitionIndex <= 70 &&
            IsNormalWeaponType(info.typeName);

        m_items.emplace_back(std::move(info));
    }

    return !m_items.empty();
}

bool ItemSchema::BuildPaintKitList()
{
    if (!m_schema)
        return false;

    auto& map = m_schema->GetPaintKits();

    if (!IsReasonableMap(map.Count(), map.m_Elements, MAX_REASONABLE_PAINT_KITS))
        return false;

    m_paintKits.reserve(map.Count());

    for (int i = 0; i < map.Count(); ++i)
    {
        const auto& node = map.Element(i);
        CPaintKit* paintKit = node.m_Value;
        PaintKitSnapshot snapshot{};

        if (!TryReadPaintKit(paintKit, snapshot) || snapshot.id < 0)
            continue;

        PaintKitInfo info;
        info.id = snapshot.id;
        info.rarity = snapshot.rarity;

        if (!TryReadGameString(snapshot.name, info.name) ||
            !TryReadGameString(snapshot.descriptionTag, info.descriptionTag))
        {
            continue;
        }

        info.displayName = LocalizeToken(info.descriptionTag);
        info.usesOldModel = snapshot.usesOldModel;

        m_paintKits.emplace_back(std::move(info));
    }

    return !m_paintKits.empty();
}

bool ItemSchema::BuildPaintKitListFromItemsGame()
{
    std::string itemsGame;
    if (!ReadGameTextFile("scripts/items/items_game.txt", itemsGame))
        return false;

    std::unordered_map<int, PaintKitInfo> kits;
    kits.reserve(1400);
    KeyValuesTokenizer tokenizer(itemsGame);
    std::string token;
    while (tokenizer.Next(token))
    {
        if (token != "paint_kits" || !tokenizer.Next(token) || token != "{")
            continue;

        while (tokenizer.Next(token))
        {
            if (token == "}") break;
            const int id = ParseInt(token);
            if (!tokenizer.Next(token) || token != "{") continue;

            PaintKitInfo kit{};
            kit.id = id;
            int depth=1;
            while (depth>0 && tokenizer.Next(token))
            {
                if(token=="{") {++depth;continue;}
                if(token=="}") {--depth;continue;}
                if(depth!=1) continue;
                const std::string key=token;
                if(!tokenizer.Next(token)) break;
                if(token=="{") {++depth;continue;}
                if(key=="name") kit.name=token;
                else if(key=="description_tag") kit.descriptionTag=token;
                else if(key=="description_string" && kit.descriptionTag.empty()) kit.descriptionTag=token;
                else if(key=="rarity") kit.rarity=ParseInt(token);
            }

            if(id<=0 || kit.name.empty()) continue;
            if(kit.descriptionTag.empty()) kit.descriptionTag=kit.name;
            kit.displayName=LocalizeToken(kit.descriptionTag);
            kits[id]=std::move(kit); // later update blocks override older metadata for the same id.
        }
    }
    if(kits.size()<500) return false;

    // preserve rarity values from the live map where available and retain the
    // latest textual name/tag for the rest. Merge by stable paint-kit ID.
    for(auto& current:m_paintKits) {
        const auto it=kits.find(current.id);
        if(it!=kits.end()) it->second.rarity=current.rarity;
    }
    m_paintKits.clear();
    m_paintKits.reserve(kits.size());
    for(auto& [id,kit]:kits) { (void)id; m_paintKits.emplace_back(std::move(kit)); }
    std::printf("[ evo ] paint kits recovered from items_game: %zu\n",m_paintKits.size());
    return true;
}

void ItemSchema::BuildPaintKitCollectionList()
{
    std::string itemsGame;
    if (!ReadGameTextFile("scripts/items/items_game.txt", itemsGame))
        return;

    std::unordered_map<std::string, PaintKitInfo*> kitsByName;
    kitsByName.reserve(m_paintKits.size());
    for (PaintKitInfo& kit : m_paintKits)
        if (!kit.name.empty())
            kitsByName.emplace(kit.name, &kit);

    // a paint kit's base rarity is not necessarily its rarity inside a case.
    // the case loot lists contain the tiers used by the finish browser.
    std::unordered_map<std::string, std::unordered_map<std::string, int>> tiersBySet;
    const auto caseTierForLootList = [](std::string_view listName, std::string& setKey)
    {
        struct TierSuffix { std::string_view suffix; int tier; };
        constexpr TierSuffix tiers[] =
        {
            { "_ancient", 4 },
            { "_legendary", 3 },
            { "_mythical", 2 },
            { "_rare", 1 },
        };

        for (const TierSuffix& tier : tiers)
        {
            if (!listName.ends_with(tier.suffix))
                continue;

            const std::string_view stem = listName.substr(0, listName.size() - tier.suffix.size());
            if (stem.rfind("crate_", 0) == 0)
                setKey = "set_" + std::string(stem.substr(6));
            else if (stem.rfind("set_", 0) == 0)
                setKey.assign(stem);
            else
                return 0;

            return tier.tier;
        }

        return 0;
    };

    std::string token;
    KeyValuesTokenizer lootTokenizer(itemsGame);
    while (lootTokenizer.Next(token))
    {
        if (token != "client_loot_lists" || !lootTokenizer.Next(token) || token != "{")
            continue;

        while (lootTokenizer.Next(token))
        {
            if (token == "}")
                break;

            const std::string listName = token;
            if (!lootTokenizer.Next(token) || token != "{")
                continue;

            std::string setKey;
            const int caseTier = caseTierForLootList(listName, setKey);
            int depth = 1;
            while (depth > 0 && lootTokenizer.Next(token))
            {
                if (token == "}")
                {
                    --depth;
                    continue;
                }
                if (token == "{")
                {
                    ++depth;
                    continue;
                }

                const std::string key = token;
                if (!lootTokenizer.Next(token))
                    break;
                if (token == "{")
                {
                    ++depth;
                    continue;
                }

                if (caseTier == 0 || depth != 1)
                    continue;

                const std::size_t open = key.find('[');
                const std::size_t close = open == std::string::npos ? std::string::npos : key.find(']', open + 1);
                if (close == std::string::npos || close <= open + 1 || key.compare(close + 1, 7, "weapon_") != 0)
                    continue;

                const std::string paintKitName = key.substr(open + 1, close - open - 1);
                int& mappedTier = tiersBySet[setKey][paintKitName];
                mappedTier = (std::max)(mappedTier, caseTier);
            }
        }
    }

    KeyValuesTokenizer tokenizer(itemsGame);
    std::size_t mapped = 0;
    int collectionOrder = 0;
    while (tokenizer.Next(token))
    {
        if (token != "item_sets" || !tokenizer.Next(token) || token != "{")
            continue;

        // items_game.txt contains many item_sets blocks, including separate
        // blocks for recent weapon cases. Reading only the first one leaves
        // those finishes without a collection label.
        while (tokenizer.Next(token))
        {
            if (token == "}")
                break;

            const std::string setKey = token;
            if (!tokenizer.Next(token) || token != "{")
                continue;

            int depth = 1;
            bool readingItems = false;
            bool isCollection = false;
            std::string collectionToken;
            std::vector<std::string> paintKitNames;

            while (depth > 0 && tokenizer.Next(token))
            {
                if (token == "}")
                {
                    if (readingItems && depth == 2)
                        readingItems = false;
                    --depth;
                    continue;
                }

                if (token == "{")
                {
                    ++depth;
                    continue;
                }

                const std::string key = token;
                if (!tokenizer.Next(token))
                    break;

                if (token == "{")
                {
                    ++depth;
                    if (depth == 2 && key == "items")
                        readingItems = true;
                    continue;
                }

                if (readingItems && depth == 2)
                {
                    const std::size_t open = key.find('[');
                    const std::size_t close = open == std::string::npos ? std::string::npos : key.find(']', open + 1);
                    if (close != std::string::npos && close > open + 1)
                        paintKitNames.emplace_back(key.substr(open + 1, close - open - 1));
                }
                else if (depth == 1)
                {
                    if (key == "is_collection")
                        isCollection = token == "1";
                    else if (key == "name")
                        collectionToken = token;
                }
            }

            if (!isCollection || collectionToken.empty() || paintKitNames.empty())
                continue;

            const int caseOrder = ++collectionOrder;
            std::string collectionName = LocalizeToken(collectionToken);
            if (collectionName.empty())
            {
                std::string fallback = collectionToken;
                if (!fallback.empty() && fallback.front() == '#')
                    fallback.erase(fallback.begin());
                constexpr std::string_view prefix = "CSGO_set_";
                if (fallback.rfind(prefix, 0) == 0)
                    fallback.erase(0, prefix.size());
                collectionName = HumanizeName(std::move(fallback));
            }

            // the browser uses compact case headings, matching the in-game
            // labels without their decorative article and suffix.
            constexpr std::string_view article = "The ";
            constexpr std::string_view suffix = " Collection";
            if (collectionName.rfind(article, 0) == 0)
                collectionName.erase(0, article.size());
            if (collectionName.size() > suffix.size() &&
                collectionName.compare(collectionName.size() - suffix.size(), suffix.size(), suffix) == 0)
            {
                collectionName.resize(collectionName.size() - suffix.size());
            }

            for (const std::string& paintKitName : paintKitNames)
            {
                const auto kit = kitsByName.find(paintKitName);
                if (kit == kitsByName.end() || !kit->second->collectionName.empty())
                    continue;
                kit->second->collectionName = collectionName;
                kit->second->caseOrder = caseOrder;
                const auto setTiers = tiersBySet.find(setKey);
                if (setTiers != tiersBySet.end())
                {
                    const auto tier = setTiers->second.find(paintKitName);
                    if (tier != setTiers->second.end())
                        kit->second->caseTier = tier->second;
                }
                ++mapped;
            }
        }
    }

    std::printf("[ evo ] paintkit collections mapped: %zu\n", mapped);
}

void ItemSchema::BuildStickerKitList()
{
    std::string itemsGame;

    if (!ReadGameTextFile("scripts/items/items_game.txt", itemsGame))
        return;

    KeyValuesTokenizer tokenizer(itemsGame);
    std::string token;
    bool foundSection = false;

    while (tokenizer.Next(token))
    {
        if (token != "sticker_kits")
            continue;

        if (tokenizer.Next(token) && token == "{")
            foundSection = true;

        break;
    }

    if (!foundSection)
        return;

    m_stickerKits.reserve(12000);

    while (tokenizer.Next(token))
    {
        if (token == "}")
            break;

        const int id = ParseInt(token);

        if (!tokenizer.Next(token) || token != "{")
            continue;

        StickerKitInfo info{};
        info.id = id;

        int depth = 1;

        while (depth > 0 && tokenizer.Next(token))
        {
            if (token == "{")
            {
                ++depth;
                continue;
            }

            if (token == "}")
            {
                --depth;
                continue;
            }

            if (depth != 1)
                continue;

            const std::string key = token;

            if (!tokenizer.Next(token))
                break;

            if (token == "{")
            {
                ++depth;
                continue;
            }

            if (key == "name")
                info.name = token;
            else if (key == "item_name")
                info.itemName = token;
            else if (key == "sticker_material")
                info.material = token;
        }

        if (info.id <= 0 || info.material.empty())
            continue;

        info.displayName = LocalizeToken(info.itemName);

        if (info.displayName.empty())
            info.displayName = HumanizeName(info.name);

        constexpr const char* DISPLAY_PREFIX = "Sticker | ";

        if (info.displayName.rfind(DISPLAY_PREFIX, 0) == 0)
            info.displayName.erase(0, std::strlen(DISPLAY_PREFIX));

        info.sortName = LowercaseAscii(info.displayName);

        info.searchText.reserve(
            info.displayName.size() + info.name.size() + info.itemName.size() +
            info.material.size() + 32);
        info.searchText = info.displayName;
        info.searchText += '\n';
        info.searchText += info.name;
        info.searchText += '\n';
        info.searchText += info.itemName;
        info.searchText += '\n';
        info.searchText += info.material;
        info.searchText += '\n';
        info.searchText += std::to_string(info.id);
        info.searchText = LowercaseAscii(std::move(info.searchText));

        m_stickerKits.emplace_back(std::move(info));
    }
}

bool ItemSchema::IsPaintKitForItem(const char* itemName, const char* paintKitName) const
{
    if (!I::FileSystem || !itemName || !*itemName || !paintKitName || !*paintKitName)
        return false;

    std::string path = "panorama/images/econ/default_generated/";
    path.reserve(path.size() + std::strlen(itemName) + std::strlen(paintKitName) + 20);

    path += itemName;
    path += "_";
    path += paintKitName;
    path += "_light_png.vtex_c";

    return I::FileSystem->Exists(path.c_str(), "GAME");
}

bool ItemSchema::BuildCompatiblePaintKitList(std::uint16_t definitionIndex)
{
    if (!I::FileSystem)
        return false;

    if (m_itemPaintKits.contains(definitionIndex))
        return true;

    const ItemDefinitionInfo* itemDefinition = GetItem(definitionIndex);

    if (!itemDefinition)
        return false;

    if ((!itemDefinition->isWeapon && !itemDefinition->isKnife && !itemDefinition->isGlove) ||
        itemDefinition->itemName.empty())
    {
        return false;
    }

    std::vector<PaintKitInfo> compatible;
    compatible.reserve(128);

    PaintKitInfo defaultKit;
    defaultKit.id = 0;
    defaultKit.rarity = 0;
    defaultKit.name = "default";
    defaultKit.descriptionTag = "Default";
    defaultKit.displayName = "Default";

    compatible.emplace_back(std::move(defaultKit));

    for (const auto& paintKit : m_paintKits)
    {
        if (paintKit.id <= 0 || paintKit.name.empty())
            continue;

        if (!IsPaintKitForItem(itemDefinition->itemName.c_str(), paintKit.name.c_str()))
            continue;

        compatible.emplace_back(paintKit);
    }

    m_itemPaintKits.emplace(definitionIndex, std::move(compatible));
    return true;
}

const ItemDefinitionInfo* ItemSchema::GetItem(std::uint16_t definitionIndex) const
{
    const auto it = std::lower_bound(
        m_items.begin(),
        m_items.end(),
        definitionIndex,
        [](const ItemDefinitionInfo& item, std::uint16_t index)
    {
        return item.definitionIndex < index;
    }
    );

    if (it == m_items.end() || it->definitionIndex != definitionIndex)
        return nullptr;

    return &*it;
}

const PaintKitInfo* ItemSchema::GetPaintKit(int paintKitId) const
{
    const auto it = std::lower_bound(
        m_paintKits.begin(),
        m_paintKits.end(),
        paintKitId,
        [](const PaintKitInfo& paintKit, int id)
    {
        return paintKit.id < id;
    }
    );

    if (it == m_paintKits.end() || it->id != paintKitId)
        return nullptr;

    return &*it;
}

const StickerKitInfo* ItemSchema::GetStickerKit(int stickerKitId) const
{
    const auto it = std::lower_bound(
        m_stickerKits.begin(),
        m_stickerKits.end(),
        stickerKitId,
        [](const StickerKitInfo& stickerKit, int id)
    {
        return stickerKit.id < id;
    });

    if (it == m_stickerKits.end() || it->id != stickerKitId)
        return nullptr;

    return &*it;
}

const std::vector<PaintKitInfo>* ItemSchema::GetPaintKitsForItem(std::uint16_t definitionIndex)
{
    auto it = m_itemPaintKits.find(definitionIndex);

    if (it != m_itemPaintKits.end())
        return &it->second;

    if (!BuildCompatiblePaintKitList(definitionIndex))
        return nullptr;

    it = m_itemPaintKits.find(definitionIndex);

    return it != m_itemPaintKits.end() ? &it->second : nullptr;
}
