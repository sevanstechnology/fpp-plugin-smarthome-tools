#pragma once

#include <json/json.h>

#include <memory>
#include <string>

namespace sh {

inline Json::Value parseJson(std::string const& text) {
    Json::Value v;
    Json::CharReaderBuilder b;
    std::unique_ptr<Json::CharReader> r(b.newCharReader());
    std::string errs;
    if (text.empty() || !r->parse(text.data(), text.data() + text.size(), &v, &errs)) {
        return Json::Value();
    }
    return v;
}

inline std::string writeJson(Json::Value const& v) {
    Json::StreamWriterBuilder b;
    b["indentation"] = "";
    return Json::writeString(b, v);
}

}  // namespace sh
