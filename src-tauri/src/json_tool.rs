//! JSON 格式化业务。保留对象字段顺序和任意精度数字，避免格式化改变数值。
mod query;
use serde::Serialize;
use serde_json::Value;

fn pretty(value: &Value) -> Result<String, String> {
    let mut bytes = Vec::new();
    let mut serializer = serde_json::Serializer::with_formatter(
        &mut bytes,
        serde_json::ser::PrettyFormatter::with_indent(b"    "),
    );
    value
        .serialize(&mut serializer)
        .map_err(|err| err.to_string())?;
    String::from_utf8(bytes).map_err(|err| err.to_string())
}

pub fn filter(text: &str, expression: &str) -> Result<String, String> {
    let value = serde_json::from_str(text).map_err(|err| format!("请先修正 JSON：{err}"))?;
    pretty(&query::select(value, expression)?)
}

pub fn transform(text: &str, operation: &str) -> Result<String, String> {
    match operation {
        "escape" => serde_json::to_string(text).map_err(|err| err.to_string()),
        "unescape" => serde_json::from_str::<String>(text)
            .map_err(|_| "反转义需要一个 JSON 字符串，例如 \"{\\\"key\\\":1}\"".into()),
        "typescript" => {
            let value = serde_json::from_str(text).map_err(|err| format!("JSON 无效：{err}"))?;
            Ok(format!("type Root = {};", typescript(&value, 0)))
        }
        _ => Err("未知 JSON 操作".into()),
    }
}

fn typescript(value: &Value, depth: usize) -> String {
    match value {
        Value::Null => "null".into(),
        Value::Bool(_) => "boolean".into(),
        Value::Number(_) => "number".into(),
        Value::String(_) => "string".into(),
        Value::Array(items) => {
            let types: std::collections::BTreeSet<_> =
                items.iter().map(|item| typescript(item, depth)).collect();
            if types.is_empty() {
                "unknown[]".into()
            } else {
                format!(
                    "Array<{}>",
                    types.into_iter().collect::<Vec<_>>().join(" | ")
                )
            }
        }
        Value::Object(fields) => {
            if fields.is_empty() {
                return "Record<string, unknown>".into();
            }
            let mut output = String::from("{\n");
            for (key, value) in fields {
                let key = serde_json::to_string(key).expect("JSON key serialization");
                output.push_str(&format!(
                    "{}{}: {};\n",
                    "    ".repeat(depth + 1),
                    key,
                    typescript(value, depth + 1)
                ));
            }
            output.push_str(&format!("{}}}", "    ".repeat(depth)));
            output
        }
    }
}
pub fn format(text: &str, compact: bool) -> Result<String, String> {
    let value: serde_json::Value = serde_json::from_str(text).map_err(|err| {
        format!(
            "JSON 无效（第 {} 行，第 {} 列）：{}",
            err.line(),
            err.column(),
            err
        )
    })?;
    if compact {
        serde_json::to_string(&value)
    } else {
        return pretty(&value);
    }
    .map_err(|err| err.to_string())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn formatting_preserves_large_numbers_and_key_order() {
        let input = r#"{"z":123456789012345678901234567890,"a":[true,null,"中文"]}"#;
        let formatted = format(input, false).unwrap();
        assert!(formatted.contains("123456789012345678901234567890"));
        assert!(formatted.find("\"z\"").unwrap() < formatted.find("\"a\"").unwrap());
        assert_eq!(format(&formatted, true).unwrap(), input);
    }
    #[test]
    fn invalid_json_reports_location_without_replacing_input() {
        let err = format("{\n \"key\":\n}", false).unwrap_err();
        assert!(err.contains("第 3 行"));
    }

    #[test]
    fn escaping_roundtrips_unicode_and_large_numbers_without_parsing_them() {
        let input = "{\n\"中文\":123456789012345678901234567890\n}";
        let escaped = transform(input, "escape").unwrap();
        assert_eq!(transform(&escaped, "unescape").unwrap(), input);
        assert!(transform("{}", "unescape").is_err());
    }

    #[test]
    fn typescript_handles_empty_arrays_mixed_types_and_escaped_keys() {
        let output = transform(
            r#"{"items":[1,"a",null],"empty":[],"quote\"key":true}"#,
            "typescript",
        )
        .unwrap();
        assert!(output.contains("Array<null | number | string>"));
        assert!(output.contains("unknown[]"));
        assert!(output.contains(r#""quote\"key": boolean"#));
    }
}
