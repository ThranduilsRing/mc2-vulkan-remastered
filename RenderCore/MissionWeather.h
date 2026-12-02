#pragma once

#include "../3rdparty/include/nlohmann/json.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace RenderCore {

inline constexpr unsigned kMissionWeatherTickHz = 30;

struct WeatherConditions {
    enum class Field { Rain, Snow, Hail, Visibility, Temperature, East, North, HighEast, HighNorth,
                       Drain, Melt, Dust, Lightning, Count };
    using enum Field;
    std::array<double, std::to_underlying(Field::Count)> values{};
    // Base, top and coverage, keyed by the authored layer ID.
    std::map<std::string, std::array<double, 3>> clouds;
    double operator[](Field field) const { return values[std::to_underlying(field)]; }
    double& operator[](Field field) { return values[std::to_underlying(field)]; }
};

struct WeatherSample {
    WeatherConditions conditions;
    double wetnessMm = 0;
    double snowWaterMm = 0;
};

class MissionWeather {
    using Json = nlohmann::json;
    struct Key { double at, duration; WeatherConditions target; };
    WeatherConditions initial_;
    std::vector<Key> keys_;

    static void require(bool valid, std::string_view reason) {
        if (!valid) throw std::invalid_argument(std::string(reason));
    }

    static void object(const Json& doc, std::initializer_list<std::string_view> keys) {
        require(doc.is_object(), "expected weather object");
        for (auto it = doc.begin(); it != doc.end(); ++it)
            require(std::find(keys.begin(), keys.end(), it.key()) != keys.end(), "unknown weather field");
    }

    static double number(const Json& value) {
        require(value.is_number(), "expected weather number");
        const auto result = value.get<double>();
        require(std::isfinite(result), "non-finite weather number");
        return result;
    }

    static std::string presetId(const Json& value) {
        const auto id = value.get<std::string>();
        const auto slash = id.find('/');
        require(slash > 0 && slash < id.size() - 1 &&
                id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-/", 0) == std::string::npos &&
                id.find('/', slash + 1) == std::string::npos, "invalid weather preset ID");
        return id;
    }

    static WeatherConditions conditions(const Json& doc) {
        using C = WeatherConditions;
        object(doc, {"environment", "rainMmH", "snowMmH", "hailMmH", "visibilityM", "temperatureC",
                     "windLowMps", "windHighMps", "drainMmH", "meltMmH", "dustDensity",
                     "lightningPerMinute", "clouds"});
        WeatherConditions result;
        for (const auto* name : {"windLowMps", "windHighMps"}) {
            const auto& wind = doc.at(name);
            require(wind.is_array() && wind.size() == 2, "weather wind requires east and north");
            const auto east = name == std::string_view("windLowMps") ? C::East : C::HighEast;
            result[east] = number(wind.at(0));
            result[east == C::East ? C::North : C::HighNorth] = number(wind.at(1));
        }
        const auto rate = [&](std::string_view name, double fallback) {
            const auto value = doc.contains(name) ? number(doc.at(name)) : fallback;
            require(value >= 0, "negative weather rate");
            return value;
        };
        result[C::Rain] = rate("rainMmH", -1);
        result[C::Snow] = rate("snowMmH", -1);
        result[C::Hail] = rate("hailMmH", -1);
        result[C::Drain] = rate("drainMmH", 1);
        result[C::Melt] = rate("meltMmH", 0);
        result[C::Dust] = rate("dustDensity", 0);
        result[C::Lightning] = rate("lightningPerMinute", 0);
        result[C::Temperature] = number(doc.at("temperatureC"));
        result[C::Visibility] = number(doc.at("visibilityM"));
        require(result[C::Visibility] > 0 && result[C::Dust] <= 1, "invalid visibility or dust");
        if (doc.contains("clouds")) {
            const auto& clouds = doc.at("clouds");
            require(clouds.is_array() && clouds.size() <= 2, "invalid cloud list");
            for (const auto& layer : clouds) {
                object(layer, {"id", "baseM", "topM", "coverage"});
                const auto id = layer.at("id").get<std::string>();
                const auto base = number(layer.at("baseM")), top = number(layer.at("topM"));
                const auto coverage = number(layer.at("coverage"));
                const auto [position, inserted] = result.clouds.emplace(id, std::array{base, top, coverage});
                require(!id.empty() && top > base && coverage >= 0 && coverage <= 1 && inserted,
                        "invalid cloud layer");
            }
        }
        const auto& environment = doc.at("environment");
        require(environment == "atmosphere" || environment == "airless", "invalid weather environment");
        require(environment != "airless" || (result.clouds.empty() && result[C::Rain] == 0 &&
                result[C::Snow] == 0 && result[C::Hail] == 0), "airless weather has clouds or precipitation");
        return result;
    }

    static WeatherConditions blend(const WeatherConditions& a, const WeatherConditions& b, double fraction) {
        WeatherConditions result;
        for (std::size_t i = 0; i < result.values.size(); ++i)
            result.values[i] = std::lerp(a.values[i], b.values[i], fraction);
        for (const auto& [id, layer] : a.clouds) {
            const auto end = b.clouds.contains(id) ? b.clouds.at(id) : std::array{layer[0], layer[1], 0.0};
            const auto coverage = std::lerp(layer[2], end[2], fraction);
            if (coverage > 0)
                result.clouds.emplace(id, std::array{std::lerp(layer[0], end[0], fraction),
                    std::lerp(layer[1], end[1], fraction), coverage});
        }
        for (const auto& [id, layer] : b.clouds)
            if (!a.clouds.contains(id) && layer[2] * fraction > 0)
                result.clouds.emplace(id, std::array{layer[0], layer[1], layer[2] * fraction});
        return result;
    }

    static double reservoir(double value, double a, double b, double seconds) {
        if (a * b < 0) {
            const auto first = seconds * a / (a - b);
            value = std::max(0.0, value + a * first / 7200);
            seconds -= first;
            a = 0;
        }
        return std::max(0.0, value + (a + b) * seconds / 7200);
    }

public:
    template<class ReadPreset>
    static MissionWeather resolve(const Json& doc, ReadPreset readPreset) {
        object(doc, {"schemaVersion", "preset", "seed", "overrides", "timeline", "rules"});
        require(doc.at("schemaVersion") == 1 && number(doc.at("seed")) >= 0 &&
                std::floor(number(doc.at("seed"))) == number(doc.at("seed")), "invalid weather version or seed");
        if (doc.contains("rules"))
            require(doc.at("rules") == Json{{"profile", "stock"}}, "weather rules must be stock");
        const auto resolvePreset = [&](const Json& value, const Json& overrides) {
            const auto id = presetId(value);
            const auto preset = readPreset(id);
            object(preset, {"schemaVersion", "id", "weather"});
            require(preset.at("schemaVersion") == 1 && preset.at("id") == id, "invalid weather preset version or identity");
            auto fields = preset.at("weather");
            auto resolved = conditions(fields);
            require(overrides.is_object(), "invalid weather overrides");
            if (!overrides.empty()) {
                fields.update(overrides);
                resolved = conditions(fields);
            }
            return resolved;
        };
        MissionWeather result;
        result.initial_ = resolvePreset(doc.at("preset"), doc.value("overrides", Json::object()));
        const auto keys = doc.value("timeline", Json::array());
        require(keys.is_array(), "invalid weather timeline");
        double last = -1;
        for (const auto& key : keys) {
            object(key, {"atSeconds", "blendSeconds", "to"});
            const auto at = number(key.at("atSeconds")), duration = number(key.at("blendSeconds"));
            require(at >= 0 && at > last && duration >= 0, "invalid weather timeline order or duration");
            result.keys_.push_back({at, duration, resolvePreset(key.at("to"), Json::object())});
            last = at;
        }
        return result;
    }

    WeatherSample sample(unsigned long tick, unsigned tickHz) const {
        using C = WeatherConditions;
        const double now = static_cast<double>(tick) / tickHz;
        WeatherSample sample;
        auto source = initial_;
        const auto* target = &initial_;
        double start = 0, duration = 0;
        const auto integrate = [&](const C& a, const C& b, double seconds) {
            const auto wet = [](const C& c) { return c[C::Rain] + c[C::Hail] - c[C::Drain]; };
            const auto snow = [](const C& c) { return c[C::Snow] - c[C::Melt]; };
            sample.wetnessMm = reservoir(sample.wetnessMm, wet(a), wet(b), seconds);
            sample.snowWaterMm = reservoir(sample.snowWaterMm, snow(a), snow(b), seconds);
        };
        const auto advance = [&](double end) {
            const auto blended = std::min(end - start, duration);
            auto current = duration > 0 ? blend(source, *target, blended / duration) : *target;
            integrate(source, current, blended);
            integrate(*target, *target, end - start - blended);
            source = std::move(current);
            start = end;
        };
        for (const auto& key : keys_) {
            if (key.at > now) break;
            advance(key.at);
            target = &key.target;
            duration = key.duration;
        }
        advance(now);
        sample.conditions = std::move(source);
        return sample;
    }
};
} // namespace RenderCore
