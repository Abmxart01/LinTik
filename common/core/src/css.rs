use serde::Serialize;

#[derive(Debug, Serialize, PartialEq, Eq)]
pub struct CssError {
    pub line: usize,
    pub message: String,
}

/// Structural CSS check: balanced braces/brackets/parens, closed strings and
/// comments, and declarations that have a property and a value. It does not
/// know which property names exist; the browser ignores unknown ones.
pub fn validate(src: &str) -> Vec<CssError> {
    let mut errors = Vec::new();
    if src.len() > 200_000 {
        errors.push(CssError { line: 1, message: "Stylesheet is larger than 200 KB".into() });
        return errors;
    }
    let mut line = 1;
    let mut stack: Vec<(char, usize)> = Vec::new();
    let mut chunk = String::new();
    let mut chunk_line = 1;
    let mut chars = src.chars().peekable();

    while let Some(c) = chars.next() {
        if c == '/' && chars.peek() == Some(&'*') {
            chars.next();
            let start = line;
            let mut prev = ' ';
            let mut closed = false;
            for d in chars.by_ref() {
                if d == '\n' { line += 1; }
                if prev == '*' && d == '/' { closed = true; break; }
                prev = d;
            }
            if !closed {
                errors.push(CssError { line: start, message: "Comment is never closed".into() });
            }
            continue;
        }
        if chunk.trim().is_empty() && !c.is_whitespace() {
            chunk_line = line;
        }
        match c {
            '\n' => { line += 1; chunk.push(' '); }
            '"' | '\'' => {
                let start = line;
                chunk.push(c);
                let mut closed = false;
                while let Some(d) = chars.next() {
                    if d == '\\' {
                        chunk.push(d);
                        if let Some(e) = chars.next() { chunk.push(e); }
                        continue;
                    }
                    if d == '\n' { line += 1; break; }
                    chunk.push(d);
                    if d == c { closed = true; break; }
                }
                if !closed {
                    errors.push(CssError { line: start, message: "String is never closed".into() });
                }
            }
            '(' | '[' => { stack.push((c, line)); chunk.push(c); }
            ')' | ']' => {
                let want = if c == ')' { '(' } else { '[' };
                match stack.last() {
                    Some((o, _)) if *o == want => { stack.pop(); }
                    _ => errors.push(CssError { line, message: format!("Unexpected '{c}'") }),
                }
                chunk.push(c);
            }
            '{' => {
                if chunk.trim().is_empty() {
                    errors.push(CssError { line, message: "Missing selector before '{'".into() });
                }
                stack.push(('{', line));
                chunk.clear();
            }
            '}' => {
                check_declaration(&chunk, chunk_line, &mut errors);
                chunk.clear();
                while matches!(stack.last(), Some((o, _)) if *o != '{') {
                    if let Some((o, l)) = stack.pop() {
                        errors.push(CssError { line: l, message: format!("'{o}' is never closed") });
                    }
                }
                if stack.pop().is_none() {
                    errors.push(CssError { line, message: "Unexpected '}'".into() });
                }
            }
            ';' if !stack.iter().any(|(o, _)| *o != '{') => {
                if stack.is_empty() {
                    if !chunk.trim_start().starts_with('@') {
                        errors.push(CssError { line: chunk_line, message: "Declaration outside of a rule".into() });
                    }
                } else {
                    check_declaration(&chunk, chunk_line, &mut errors);
                }
                chunk.clear();
            }
            _ => chunk.push(c),
        }
    }
    for (o, l) in stack {
        errors.push(CssError { line: l, message: format!("'{o}' is never closed") });
    }
    if !chunk.trim().is_empty() {
        errors.push(CssError { line: chunk_line, message: "Incomplete rule at end of stylesheet".into() });
    }
    errors.truncate(20);
    errors
}

fn check_declaration(chunk: &str, line: usize, errors: &mut Vec<CssError>) {
    let d = chunk.trim();
    if d.is_empty() || d.starts_with('@') {
        return;
    }
    match d.split_once(':') {
        None => errors.push(CssError { line, message: format!("Expected 'property: value', found '{}'", d.chars().take(40).collect::<String>()) }),
        Some((p, v)) => {
            let p = p.trim();
            if p.is_empty() || p.contains(char::is_whitespace) {
                errors.push(CssError { line, message: "Invalid property name (missing ';' on the previous line?)".into() });
            } else if v.trim().is_empty() && !p.starts_with("--") {
                errors.push(CssError { line, message: format!("Property '{p}' has no value") });
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn accepts_real_world_css() {
        let ok = "@import url('https://fonts.googleapis.com/css?family=Inter;wght@400');\n/* a { */\n.chat-message{color:#fff; background:url(\"data:image/png;base64,a}b\")}\n@keyframes in{from{opacity:0}to{opacity:1}}\n@media (max-width:5px){.a:hover::after{content:'}';}}\n.b{--x:;}";
        assert_eq!(validate(ok), vec![]);
    }

    #[test]
    fn reports_errors_with_lines() {
        assert_eq!(validate(".a {\n color red;\n}")[0].line, 2);
        assert!(!validate(".a { color: red;").is_empty());
        assert!(!validate(".a { color: red; } }").is_empty());
        assert!(!validate(".a { content: 'x; }").is_empty());
        assert!(!validate("/* open").is_empty());
        assert!(!validate(".a { width: calc(1px; }").is_empty());
    }
}
