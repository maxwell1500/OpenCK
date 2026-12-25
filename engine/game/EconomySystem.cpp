#include "game/EconomySystem.hpp"

#include <algorithm>
#include <cmath>

namespace openck {

bool EconomySystem::IsMerchant(int services)
{
    return (services & EconomyService::kTradeMask) != 0;
}

bool EconomySystem::MerchantTradesType(int services, const std::string &itemType)
{
    int bit = 0;
    if (itemType == "WEAP" || itemType == "AMMO")
        bit = EconomyService::kWeapon;
    else if (itemType == "ARMO")
        bit = EconomyService::kArmor;
    else if (itemType == "CLOT")
        bit = EconomyService::kClothing;
    else if (itemType == "BOOK")
        bit = EconomyService::kBooks;
    else if (itemType == "INGR")
        bit = EconomyService::kIngredients;
    else if (itemType == "LOCK")
        bit = EconomyService::kPicks;
    else if (itemType == "PROB")
        bit = EconomyService::kProbes;
    else if (itemType == "LIGH")
        bit = EconomyService::kLights;
    else if (itemType == "APPA")
        bit = EconomyService::kApparatus;
    else if (itemType == "REPA")
        bit = EconomyService::kRepairItem;
    else if (itemType == "MISC")
        bit = EconomyService::kMisc;
    else if (itemType == "ALCH")
        bit = EconomyService::kPotions;
    else
        return false;
    return (services & bit) != 0;
}

bool EconomySystem::HasRepairService(int services)
{
    return (services & EconomyService::kRepair) != 0;
}

bool EconomySystem::HasTravelService(const EsmObject &npc)
{
    return npc.type == "NPC_" && !npc.transport.empty();
}

const std::vector<std::string> &EconomySystem::AllEquipSlots()
{
    static const std::vector<std::string> kSlots = {
        "weapon",    "ammo",      "shield",  "cuirass", "helm",     "lpauldron", "rpauldron", "greaves",
        "boots",     "lgauntlet", "rgauntlet", "lbracer", "rbracer", "pants",     "shoes",     "shirt",
        "belt",      "robe",      "rglove",  "lglove",  "skirt",    "ring",      "amulet",
    };
    return kSlots;
}

const char *EconomySystem::SlotDisplayName(const std::string &slot)
{
    if (slot == "weapon") return "Weapon";
    if (slot == "ammo") return "Ammo";
    if (slot == "shield") return "Shield";
    if (slot == "cuirass") return "Cuirass";
    if (slot == "helm") return "Helm";
    if (slot == "lpauldron") return "Left Pauldron";
    if (slot == "rpauldron") return "Right Pauldron";
    if (slot == "greaves") return "Greaves";
    if (slot == "boots") return "Boots";
    if (slot == "lgauntlet") return "Left Gauntlet";
    if (slot == "rgauntlet") return "Right Gauntlet";
    if (slot == "lbracer") return "Left Bracer";
    if (slot == "rbracer") return "Right Bracer";
    if (slot == "pants") return "Pants";
    if (slot == "shoes") return "Shoes";
    if (slot == "shirt") return "Shirt";
    if (slot == "belt") return "Belt";
    if (slot == "robe") return "Robe";
    if (slot == "rglove") return "Right Glove";
    if (slot == "lglove") return "Left Glove";
    if (slot == "skirt") return "Skirt";
    if (slot == "ring") return "Ring";
    if (slot == "amulet") return "Amulet";
    if (slot == "WEAP") return "Weapon";
    if (slot == "ARMO") return "Armor";
    return "Slot";
}

std::string EconomySystem::SlotForObject(const EsmObject *object, const std::string &fallbackType)
{
    if (object != nullptr) {
        if (object->type == "WEAP")
            return "weapon";
        if (object->type == "AMMO")
            return "ammo";
        if (object->type == "ARMO") {
            if (object->armor.present) {
                switch (object->armor.type) {
                case 0: return "helm";
                case 1: return "cuirass";
                case 2: return "lpauldron";
                case 3: return "rpauldron";
                case 4: return "greaves";
                case 5: return "boots";
                case 6: return "lgauntlet";
                case 7: return "rgauntlet";
                case 8: return "shield";
                case 9: return "lbracer";
                case 10: return "rbracer";
                default: return "cuirass";
                }
            }
            return "cuirass";
        }
        if (object->type == "CLOT") {
            if (object->item.present) {
                switch (object->item.type) {
                case 0: return "pants";
                case 1: return "shoes";
                case 2: return "shirt";
                case 3: return "belt";
                case 4: return "robe";
                case 5: return "rglove";
                case 6: return "lglove";
                case 7: return "skirt";
                case 8: return "ring";
                case 9: return "amulet";
                default: return "shirt";
                }
            }
            return "shirt";
        }
    }
    if (fallbackType == "WEAP")
        return "weapon";
    if (fallbackType == "AMMO")
        return "ammo";
    if (fallbackType == "ARMO")
        return "cuirass";
    if (fallbackType == "CLOT")
        return "shirt";
    return std::string();
}

std::string EconomySystem::SlotForItem(const EsmPlugin &plugin, const std::string &itemId,
                                       const std::string &itemType)
{
    const EsmObject *object = plugin.FindObjectByEditorId(itemId);
    return SlotForObject(object, itemType);
}

float EconomySystem::ObjectWeight(const EsmObject &object)
{
    if (object.type == "WEAP" && object.weapon.present)
        return object.weapon.weight;
    if (object.type == "ARMO" && object.armor.present)
        return object.armor.weight;
    if (object.item.present)
        return object.item.weight;
    return 0.0f;
}

int EconomySystem::ObjectValue(const EsmObject &object)
{
    if (object.type == "WEAP" && object.weapon.present)
        return std::max(0, object.weapon.value);
    if (object.type == "ARMO" && object.armor.present)
        return std::max(0, object.armor.value);
    if (object.item.present)
        return std::max(0, object.item.value);
    return 0;
}

float EconomySystem::ItemWeight(const EsmPlugin &plugin, const std::string &itemId)
{
    const EsmObject *object = plugin.FindObjectByEditorId(itemId);
    return object != nullptr ? ObjectWeight(*object) : 0.0f;
}

int EconomySystem::ItemValue(const EsmPlugin &plugin, const std::string &itemId)
{
    const EsmObject *object = plugin.FindObjectByEditorId(itemId);
    return object != nullptr ? ObjectValue(*object) : 0;
}

float EconomySystem::InventoryWeight(const EsmPlugin &plugin,
                                     const std::map<std::string, std::map<std::string, int>> &inventory)
{
    float total = 0.0f;
    for (const auto &category : inventory) {
        for (const auto &item : category.second) {
            if (item.second > 0)
                total += ItemWeight(plugin, item.first) * static_cast<float>(item.second);
        }
    }
    return total;
}

int EconomySystem::BuyPrice(int baseValue, const BarterContext &context)
{
    if (baseValue <= 0)
        return 0;
    const double a = static_cast<double>(std::clamp(context.mercantile, 0, 100));
    const double b = std::min(0.1 * static_cast<double>(context.luck), 10.0);
    const double c = std::min(0.2 * static_cast<double>(context.personality), 10.0);
    const double d = static_cast<double>(std::clamp(context.merchantMercantile, 0, 100));
    const double e = std::min(0.1 * static_cast<double>(context.merchantLuck), 10.0);
    const double f = std::min(0.2 * static_cast<double>(context.merchantPersonality), 10.0);
    const double disposition = static_cast<double>(std::clamp(context.disposition, 0, 100));
    const double pcTerm = (disposition - 50.0 + a + b + c) * static_cast<double>(context.fatigueTerm);
    const double npcTerm = (d + e + f) * static_cast<double>(context.merchantFatigueTerm);
    const double buyTerm = 0.01 * (100.0 - 0.5 * (pcTerm - npcTerm));
    return std::max(1, static_cast<int>(static_cast<double>(baseValue) * buyTerm));
}

int EconomySystem::SellPrice(int baseValue, const BarterContext &context)
{
    if (baseValue <= 0)
        return 0;
    const double a = static_cast<double>(std::clamp(context.mercantile, 0, 100));
    const double b = std::min(0.1 * static_cast<double>(context.luck), 10.0);
    const double c = std::min(0.2 * static_cast<double>(context.personality), 10.0);
    const double d = static_cast<double>(std::clamp(context.merchantMercantile, 0, 100));
    const double e = std::min(0.1 * static_cast<double>(context.merchantLuck), 10.0);
    const double f = std::min(0.2 * static_cast<double>(context.merchantPersonality), 10.0);
    const double disposition = static_cast<double>(std::clamp(context.disposition, 0, 100));
    const double pcTerm = (disposition - 50.0 + a + b + c) * static_cast<double>(context.fatigueTerm);
    const double npcTerm = (d + e + f) * static_cast<double>(context.merchantFatigueTerm);
    const double sellTerm = 0.01 * (50.0 - 0.5 * (npcTerm - pcTerm));
    return std::max(1, static_cast<int>(static_cast<double>(baseValue) * sellTerm));
}

std::string EconomySystem::TravelDestinationLabel(const EsmPlugin &plugin, const EsmTransportDest &destination,
                                                   size_t index)
{
    if (!destination.cellName.empty())
        return destination.cellName;
    const float cellUnits = EsmPlugin::IsTes4Family(plugin.format) ? 4096.0f : 8192.0f;
    const int32_t gx = static_cast<int32_t>(std::floor(destination.position.x / cellUnits));
    const int32_t gy = static_cast<int32_t>(std::floor(destination.position.y / cellUnits));
    if (const EsmCell *cell = plugin.FindExteriorCell(gx, gy); cell != nullptr) {
        if (!cell->fullName.empty())
            return cell->fullName;
        if (!cell->editorId.empty())
            return cell->editorId;
    }
    return "Destination " + std::to_string(index + 1) + " (" + std::to_string(gx) + "," + std::to_string(gy) + ")";
}

} // namespace openck
