 // EUM Emulator - minimal dependency-free JSON (no third-party libs: keeps the
 // installer small and the build reproducible/auditable).
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace eum::json {

class Value;
using Array = std::vector<Value>;
using Object = std::map<std::string, Value, std::less<>>;

class Value {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    Value() = default;
    Value(bool v) : type_(Type::Bool), bool_(v) {}
    Value(double v) : type_(Type::Number), num_(v) {}
    Value(int v) : type_(Type::Number), num_(static_cast<double>(v)) {}
    Value(const char* v) : type_(Type::String), str_(v) {}
    Value(std::string v) : type_(Type::String), str_(std::move(v)) {}

    static Value array() { Value v; v.type_ = Type::Array; v.arr_ = std::make_shared<Array>(); return v; }
    static Value object() { Value v; v.type_ = Type::Object; v.obj_ = std::make_shared<Object>(); return v; }

    Type type() const { return type_; }
    bool is_null() const { return type_ == Type::Null; }
    bool is_object() const { return type_ == Type::Object; }
    bool is_array() const { return type_ == Type::Array; }
    bool is_string() const { return type_ == Type::String; }
    bool is_number() const { return type_ == Type::Number; }

    bool as_bool(bool fallback = false) const { return type_ == Type::Bool ? bool_ : fallback; }
    double as_number(double fallback = 0.0) const { return type_ == Type::Number ? num_ : fallback; }
    int as_int(int fallback = 0) const { return type_ == Type::Number ? static_cast<int>(num_) : fallback; }
    const std::string& as_string() const;

    const Array& items() const;
    Array& items();
    const Object& members() const;
    Object& members();

    bool contains(std::string_view key) const;
    // Never throws: returns a static Null value when the key is absent.
    const Value& at(std::string_view key) const;
    Value& operator[](std::string_view key);

    void push(Value v);
    std::size_t size() const;

private:
    Type type_ = Type::Null;
    bool bool_ = false;
    double num_ = 0.0;
    std::string str_;
    std::shared_ptr<Array> arr_;
    std::shared_ptr<Object> obj_;
};

struct ParseResult {
    bool ok = false;
    Value value;
    std::string error;
    std::size_t offset = 0;
};

ParseResult parse(std::string_view text);
std::string dump(const Value& value, bool pretty = true);

std::string escape(std::string_view s);
// Helpers used by the profile/CLI layers.
std::string_view type_name(Value::Type t);

}  // namespace eum::json
