// OpenCK v3.0: zero-Qt inventory slots, item valuation and Morrowind barter pricing.
#pragma once

#include "io/EsmReader.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace openck {

namespace EconomyService {
constexpr int kWeapon = 0x00001;
constexpr int kArmor = 0x00002;
constexpr int kClothing = 0x00004;
constexpr int kBooks = 0x00008;
constexpr int kIngredients = 0x00010;
constexpr int kPicks = 0x00020;
constexpr int kProbes = 0x00040;
constexpr int kLights = 0x00080;
constexpr int kApparatus = 0x00100;
constexpr int kRepairItem = 0x00200;
constexpr int kMisc = 0x00400;
constexpr int kSpells = 0x00800;
constexpr int kMagicItems = 0x01000;
constexpr int kPotions = 0x02000;
constexpr int kTraining = 0x04000;
constexpr int kSpellmaking = 0x08000;
constexpr int kEnchanting = 0x10000;
constexpr int kRepair = 0x20000;
constexpr int kTradeMask = kWeapon | kArmor | kClothing | kBooks | kIngredients | kPicks | kProbes | kLights |
                           kApparatus | kRepairItem | kMisc | kPotions;
} // namespace EconomyService

struct BarterContext {
    int disposition = 50;
    int mercantile = 0;
    int luck = 40;
    int personality = 40;
    float fatigueTerm = 1.0f;
    int merchantMercantile = 0;
    int merchantLuck = 40;
    int merchantPersonality = 40;
    float merchantFatigueTerm = 1.0f;
};

class EconomySystem {
public:
    static bool IsMerchant(int services);
    static bool MerchantTradesType(int services, const std::string &itemType);
    static bool HasRepairService(int services);
    static bool HasTravelService(const EsmObject &npc);

    static const std::vector<std::string> &AllEquipSlots();
    static const char *SlotDisplayName(const std::string &slot);
    static std::string SlotForObject(const EsmObject *object, const std::string &fallbackType = std::string());
    static std::string SlotForItem(const EsmPlugin &plugin, const std::string &itemId,
                                   const std::string &fallbackType = std::string());

    static float ObjectWeight(const EsmObject &object);
    static int ObjectValue(const EsmObject &object);
    static float ItemWeight(const EsmPlugin &plugin, const std::string &itemId);
    static int ItemValue(const EsmPlugin &plugin, const std::string &itemId);
    static float InventoryWeight(const EsmPlugin &plugin,
                                 const std::map<std::string, std::map<std::string, int>> &inventory);

    static int BuyPrice(int baseValue, const BarterContext &context);
    static int SellPrice(int baseValue, const BarterContext &context);

    static std::string TravelDestinationLabel(const EsmPlugin &plugin, const EsmTransportDest &destination,
                                              size_t index);
};

} // namespace openck
