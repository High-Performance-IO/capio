# Fills in a template. The variables are those of the environment.
#
#   {{NAME}}                    the value of the variable NAME (an error if it does not exist)
#   {{#if NAME}} ... {{/if}}    the lines in between, if NAME is not empty
#   {{#unless NAME}} ... {{/unless}} the lines in between, if NAME is empty
#   {{#each NAME}} ... {{/each}} the lines in between, once for each line of NAME, with {{.}} for it
#
# A line with only a {{#...}} or {{/...}} tag is not printed. A {{NAME}} alone on its line, whose value
# has several lines, is printed with the indentation of the tag on each of them.
function fail(message) {
    print "render: " message " (line " source_line ")" > "/dev/stderr"
    failed = 1
    exit 1
}

# The index of the tag that closes the block that starts at line first
function block_end(first,    depth, i) {
    depth = 1
    for (i = first + 1; i <= count; i++) {
        if (lines[i] ~ /^[ \t]*\{\{#(if|unless|each) [A-Za-z_][A-Za-z0-9_]*\}\}[ \t]*$/) depth++
        else if (lines[i] ~ /^[ \t]*\{\{\/(if|unless|each)\}\}[ \t]*$/) depth--
        if (depth == 0) return i
    }
    source_line = first
    fail("a block is not closed")
}

function lookup(name, item) {
    if (name == ".") return item
    if (!(name in ENVIRON)) fail("unknown variable " name)
    return ENVIRON[name]
}

function emit(line, item,    out, start, stop, name, value, prefix, parts, n, k, indent) {
    out = ""
    # A tag alone on the line takes its indentation to every line of a value
    if (match(line, /^[ \t]*\{\{[A-Za-z_.][A-Za-z0-9_]*\}\}[ \t]*$/)) {
        indent = line
        sub(/\{\{.*$/, "", indent)
        name = line
        sub(/^[ \t]*\{\{/, "", name)
        sub(/\}\}[ \t]*$/, "", name)
        value = lookup(name, item)
        n = split(value, parts, "\n")
        for (k = 1; k <= n; k++) print indent parts[k]
        return
    }
    while ((start = index(line, "{{")) > 0) {
        stop = index(line, "}}")
        if (stop < start) fail("a tag is not closed")
        name = substr(line, start + 2, stop - start - 2)
        out = out substr(line, 1, start - 1) lookup(name, item)
        line = substr(line, stop + 2)
    }
    print out line
}

function render(first, last, item,    i, j, line, kind, name, n, k, values, enabled) {
    i = first
    while (i <= last) {
        line = lines[i]
        source_line = i
        if (line ~ /^[ \t]*\{\{#(if|unless|each) [A-Za-z_][A-Za-z0-9_]*\}\}[ \t]*$/) {
            kind = line
            sub(/^[ \t]*\{\{#/, "", kind)
            name = kind
            sub(/ .*$/, "", kind)
            sub(/^[a-z]+ /, "", name)
            sub(/\}\}[ \t]*$/, "", name)
            j = block_end(i)
            if (!(name in ENVIRON)) fail("unknown variable " name)
            if (kind == "each") {
                n = split(ENVIRON[name], values, "\n")
                for (k = 1; k <= n; k++) if (values[k] != "") render(i + 1, j - 1, values[k])
            } else {
                enabled = (ENVIRON[name] != "")
                if (kind == "unless") enabled = !enabled
                if (enabled) render(i + 1, j - 1, item)
            }
            i = j + 1
            continue
        }
        if (line ~ /^[ \t]*\{\{\/(if|unless|each)\}\}[ \t]*$/) fail("a closing tag without a block")
        emit(line, item)
        i++
    }
}

{ lines[++count] = $0 }
END {
    if (failed) exit 1
    render(1, count, "")
}
