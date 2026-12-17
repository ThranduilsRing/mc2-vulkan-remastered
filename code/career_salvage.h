#pragma once
// code/career_salvage.h -- GAMEPLAY-18.15 (career C7): the salvage economy of a career company. Pure rules, engine-free.
// Between contracts the hub sells what the company salvaged: a stockpiled vehicle (economy_rules.h VehicleStockpile) sells for half of
// what salvaging it costs under the game's salvage rule (salvagePriceFactor x variant cost x 1/2); a spare mech (in the bay, not in the
// force group) sells through the stock LogisticsData::sellMech at its stock price. Every sale is paid into the logistics C-bills once
// and career.funds mirrors them (B decision 1). Career only: the stock salvage and purchase screens are unchanged.
#include "career_state.h"
#include "economy_rules.h"
#include <cmath>
#include <string>

namespace mc2::career {
inline constexpr double vehicleSaleShare = 0.5;   // of the salvage cost; an original number
inline long vehicleSalePrice(long variantCost, long salvageMode) {
    if (variantCost <= 0) return 0;
    const double price = std::round(static_cast<double>(variantCost) * mc2::rules::salvagePriceFactor(salvageMode) * vehicleSaleShare);
    return price >= static_cast<double>(maxFee) ? maxFee : static_cast<long>(price);
}
struct VehicleSale { std::string name; long held = 0; long price = 0; };
// Why a sale is refused, "" when it is allowed. ledgerFunds = the logistics C-bills before the sale.
inline std::string saleRefusal(const State& s, bool forSale, long price, long ledgerFunds) {
    if (!s.active()) return "no career is running";
    if (s.phase != Phase::board && s.phase != Phase::settled) return "finish or settle the contract before selling";
    if (!forSale) return "the company does not hold this";
    if (price < 0 || price > maxFee) return "the price is out of range";
    if (ledgerFunds > maxMoney - price) return "the C-bills would pass the save bound";
    return {};
}
}
