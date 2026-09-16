//! 精度不损失的常用过滤表达式：字段、下标、map 和 filter。
//! 解析为数据操作，不执行来自剪贴板的 JavaScript。
use serde_json::Value;

#[derive(Debug)]
enum Step {
    Key(String),
    Index(usize),
    Map(Vec<Step>),
    Filter(Vec<Step>, Option<(bool, Value)>),
}

pub fn select(value: Value, expression: &str) -> Result<Value, String> {
    if expression.len() > 4096 {
        return Err("过滤表达式过长".into());
    }
    let mut expression = expression.trim();
    if let Some(rest) = expression.strip_prefix("this") {
        expression = rest;
    }
    apply(value, &parse(expression, 0)?)
}

fn parse(mut text: &str, depth: usize) -> Result<Vec<Step>, String> {
    if depth > 16 {
        return Err("过滤表达式嵌套过深".into());
    }
    let mut steps = Vec::new();
    loop {
        text = text.trim();
        if text.is_empty() {
            return Ok(steps);
        }
        if let Some(rest) = text.strip_prefix('.') {
            let end = rest
                .find(|c: char| !(c.is_alphanumeric() || c == '_' || c == '$'))
                .unwrap_or(rest.len());
            if end == 0 {
                return Err("点号后需要字段名，例如 .user.name".into());
            }
            let name = &rest[..end];
            text = rest[end..].trim_start();
            if text.starts_with('(') && matches!(name, "map" | "filter") {
                let (body, remainder) = enclosed(text, '(', ')')?;
                text = remainder;
                let (parameter, body) = body
                    .split_once("=>")
                    .ok_or("使用箭头表达式，例如 .map(x=>x.name)")?;
                let parameter = parameter
                    .trim()
                    .trim_start_matches('(')
                    .trim_end_matches(')')
                    .trim();
                if parameter.is_empty()
                    || !parameter
                        .chars()
                        .all(|c| c.is_alphanumeric() || c == '_' || c == '$')
                {
                    return Err("请输入一个有效的参数名，例如 x".into());
                }
                let suffix = body
                    .trim()
                    .strip_prefix(parameter)
                    .ok_or("表达式需要从参数开始，例如 x.name")?
                    .trim();
                if name == "map" {
                    steps.push(Step::Map(parse(suffix, depth + 1)?));
                } else if let Some((left, equal, right)) = comparison(suffix) {
                    let literal = serde_json::from_str(right.trim())
                        .map_err(|_| "比较值须为 JSON，例如 true、123 或 \"ok\"")?;
                    steps.push(Step::Filter(
                        parse(left, depth + 1)?,
                        Some((equal, literal)),
                    ));
                } else {
                    steps.push(Step::Filter(parse(suffix, depth + 1)?, None));
                }
            } else {
                steps.push(Step::Key(name.into()));
            }
        } else if text.starts_with('[') {
            let (key, remainder) = enclosed(text, '[', ']')?;
            text = remainder;
            let key = key.trim();
            if key.starts_with('"') {
                steps.push(Step::Key(
                    serde_json::from_str(key).map_err(|_| "字段名称需要完整的双引号")?,
                ));
            } else if key.starts_with('\'') && key.ends_with('\'') && key.len() >= 2 {
                steps.push(Step::Key(
                    key[1..key.len() - 1]
                        .replace("\\'", "'")
                        .replace("\\\\", "\\"),
                ));
            } else {
                steps.push(Step::Index(
                    key.parse().map_err(|_| "数组下标须为非负整数，例如 [0]")?,
                ));
            }
        } else {
            return Err("支持 .key、[0]、.map(x=>x.key) 和 .filter(x=>x.enabled)".into());
        }
    }
}

fn enclosed(text: &str, open: char, close: char) -> Result<(&str, &str), String> {
    let mut depth = 0;
    let mut quote = None;
    let mut escaped = false;
    for (index, ch) in text.char_indices() {
        if let Some(q) = quote {
            if escaped {
                escaped = false;
            } else if ch == '\\' {
                escaped = true;
            } else if ch == q {
                quote = None;
            }
            continue;
        }
        if ch == '"' || ch == '\'' {
            quote = Some(ch);
        } else if ch == open {
            depth += 1;
        } else if ch == close {
            depth -= 1;
            if depth == 0 {
                return Ok((&text[1..index], &text[index + 1..]));
            }
        }
    }
    Err(format!("缺少闭合符号 {close}"))
}

fn comparison(text: &str) -> Option<(&str, bool, &str)> {
    let mut quote = None;
    let mut escaped = false;
    let mut depth = 0;
    for (index, ch) in text.char_indices() {
        if let Some(q) = quote {
            if escaped {
                escaped = false;
            } else if ch == '\\' {
                escaped = true;
            } else if ch == q {
                quote = None;
            }
            continue;
        }
        if ch == '"' || ch == '\'' {
            quote = Some(ch);
        } else if ch == '[' || ch == '(' {
            depth += 1;
        } else if ch == ']' || ch == ')' {
            depth -= 1;
        } else if depth == 0 {
            for (operator, equal) in [("===", true), ("!==", false), ("==", true), ("!=", false)] {
                if text[index..].starts_with(operator) {
                    return Some((&text[..index], equal, &text[index + operator.len()..]));
                }
            }
        }
    }
    None
}

fn truthy(value: &Value) -> bool {
    match value {
        Value::Null => false,
        Value::Bool(value) => *value,
        Value::String(value) => !value.is_empty(),
        Value::Number(value) => value
            .to_string()
            .split(['e', 'E'])
            .next()
            .is_some_and(|mantissa| mantissa.bytes().any(|digit| matches!(digit, b'1'..=b'9'))),
        _ => true,
    }
}

fn apply(mut value: Value, steps: &[Step]) -> Result<Value, String> {
    for step in steps {
        value = match step {
            Step::Key(key) => {
                if key == "length" && value.is_array() {
                    Value::from(value.as_array().unwrap().len())
                } else {
                    value
                        .get(key)
                        .cloned()
                        .ok_or_else(|| format!("找不到字段：{key}"))?
                }
            }
            Step::Index(index) => value
                .get(*index)
                .cloned()
                .ok_or_else(|| format!("数组下标越界：{index}"))?,
            Step::Map(path) => {
                let items = value.as_array().ok_or("map 只能用于数组")?;
                Value::Array(
                    items
                        .iter()
                        .map(|item| apply(item.clone(), path))
                        .collect::<Result<_, _>>()?,
                )
            }
            Step::Filter(path, compare) => {
                let items = value.as_array().ok_or("filter 只能用于数组")?;
                let mut result = Vec::new();
                for item in items {
                    let selected = apply(item.clone(), path)?;
                    let keep = match compare {
                        Some((equal, expected)) => (selected == *expected) == *equal,
                        None => truthy(&selected),
                    };
                    if keep {
                        result.push(item.clone());
                    }
                }
                Value::Array(result)
            }
        };
    }
    Ok(value)
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn selects_nested_paths_and_preserves_large_numbers() {
        let input = serde_json::from_str(r#"{"rows":[{"id":123456789012345678901234567890,"enabled":true},{"id":2,"enabled":false}],"a.b":[[1,2]]}"#).unwrap();
        let result = select(input, ".rows.filter(x=>x.enabled).map(x=>x.id)").unwrap();
        assert_eq!(result.to_string(), "[123456789012345678901234567890]");
        let input = serde_json::from_str(r#"{"a.b":[[1,2]]}"#).unwrap();
        assert_eq!(
            select(input, "this[\"a.b\"][0][1]").unwrap(),
            Value::from(2)
        );
    }
    #[test]
    fn equality_handles_brackets_inside_keys_and_large_numbers() {
        let input = serde_json::from_str(
            r#"[{"a]b":"yes","n":12345678901234567890},{"a]b":"no","n":12345678901234567891}]"#,
        )
        .unwrap();
        let result = select(input, ".filter(x=>x[\"a]b\"]===\"yes\").map(x=>x.n)").unwrap();
        assert_eq!(result.to_string(), "[12345678901234567890]");
    }
    #[test]
    fn malformed_expressions_fail_without_evaluating_code() {
        for expression in [
            ".map(x=>alert(x))",
            ".a[",
            ".map(x=>x.constructor())",
            ".map(x=>x);fetch('url')",
            "[999]",
        ] {
            assert!(
                select(serde_json::json!([{"a": 1}]), expression).is_err(),
                "{expression}"
            );
        }
    }

    #[test]
    fn filtering_numbers_does_not_round_tiny_values_to_zero() {
        let input =
            serde_json::from_str("[0,-0.0,1e-1000,123456789012345678901234567890]").unwrap();
        assert_eq!(
            select(input, ".filter(x=>x)").unwrap().to_string(),
            "[1e-1000,123456789012345678901234567890]"
        );
    }
}
