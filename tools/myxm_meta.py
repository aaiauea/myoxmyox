# SPDX-License-Identifier: GPL-3.0-only
"""myxm_meta - schema 1 / schema 2 metadata rules shared by myxm-pack and myxm-inspect.

This mirrors the authoritative C validator in package/myx_package.c
(validate_schema). Both must accept and reject the same inputs; the test suite
(tests/test_package_schema.py) cross-checks them against the C parser.

Schema rules (docs/myxm-format.md, "Metadata schema"):
  * No `meta_schema` key -> schema 1 (V0.1). Schema-2 keys are then rejected,
    never silently ignored.
  * `meta_schema = "1"` -> schema 1, same restriction.
  * `meta_schema = "2"` -> requires `license` and `deps` (may be empty), validates
    each declared dependency and the ABI list.
  * Any other value -> rejected.

validate_metadata() returns a list of human-readable error strings; an empty
list means the declarations are valid.
"""
import re

RESERVED_PREFIXES = ("dep.",)
RESERVED_KEYS = ("license", "license_file", "deps")
DEP_FIELDS = ("version", "license", "soname")
ABI_NAMES = {"arm64-v8a": 0, "x86_64": 1, "armeabi-v7a": 2}
DEP_RES_PREFIX = "dep/"
RES_BINARY = "binary"
RES_TEXT = "text"
# First min_api whose runtimes load bundled dependencies (mirrors
# MYX_PKG_DEPENDENCY_MIN_API in package/myx_package.h).
DEPENDENCY_MIN_API = 2

_DEP_NAME_RE = re.compile(r"^[a-z0-9][a-z0-9_-]{0,31}\Z")
_VERSION_RE = re.compile(r"^[0-9]+(\.[0-9]+){0,2}\Z")
_SONAME_RE = re.compile(r"^[A-Za-z0-9._+-]{1,127}\Z")
_ID_RE = re.compile(r"^[A-Za-z0-9.+\-]+\Z")
_KEYWORDS = ("AND", "OR", "WITH")


def _is_reserved(key):
    return key in RESERVED_KEYS or key.startswith(RESERVED_PREFIXES)


def license_expr_valid(s):
    """SPDX-style expression syntax check (syntax only, not the SPDX id list)."""
    if not isinstance(s, str) or not s or len(s) > 255:
        return False
    toks = []
    i = 0
    while i < len(s):
        c = s[i]
        if c == " ":
            i += 1
        elif c in "()":
            toks.append(c); i += 1
        else:
            j = i
            while j < len(s) and s[j] not in " ()":
                j += 1
            toks.append(s[i:j]); i = j
    pos = [0]

    def peek():
        return toks[pos[0]] if pos[0] < len(toks) else None

    def take():
        t = peek(); pos[0] += 1; return t

    def ident():
        t = peek()
        if t is None or t in ("(", ")") or t in _KEYWORDS or not _ID_RE.match(t):
            return False
        take(); return True

    def term(depth):
        t = peek()
        if t == "(":
            if depth >= 8:
                return False
            take()
            if not expr(depth + 1):
                return False
            if peek() != ")":
                return False
            take(); return True
        if not ident():
            return False
        if peek() == "WITH":
            take()
            return ident()
        return True

    def expr(depth):
        if not term(depth):
            return False
        while peek() in ("AND", "OR"):
            take()
            if not term(depth):
                return False
        return True

    if not expr(0):
        return False
    return pos[0] == len(toks)


def schema_of(meta):
    """Return (schema, error or None) for the `meta_schema` key alone."""
    if "meta_schema" not in meta:
        return 1, None
    v = meta["meta_schema"]
    if not v or len(v) > 3 or not v.isdigit():
        return None, "meta_schema must be a decimal integer"
    n = int(v)
    if n == 0:
        return None, "meta_schema must be >= 1"
    if n > 2:
        return None, "unsupported meta_schema %d (this tool supports 1-2)" % n
    return n, None


def validate_metadata(meta, binaries, resources):
    """Validate schema declarations.

    meta:       dict key -> value (all METADATA keys, as strings)
    binaries:   list of ABI names (str) present in the BINARY section
    resources:  dict resource name -> type name ('other','png','text','binary')
    """
    errors = []
    reserved = [k for k in meta if _is_reserved(k)]
    schema, err = schema_of(meta)
    if err:
        return [err]
    if schema == 1:
        if reserved:
            errors.append("schema-2 key(s) %s require meta_schema = 2" % ", ".join(sorted(reserved)))
        return errors

    # ---- schema 2 ----
    if "license" not in meta:
        return ["schema 2 requires a 'license' key"]
    if not license_expr_valid(meta["license"]):
        errors.append("malformed license expression %r" % meta["license"])

    if "license_file" in meta:
        lf = meta["license_file"]
        if not lf or lf not in resources:
            errors.append("license_file %r does not name a RESOURCES entry" % lf)
        elif resources[lf] != RES_TEXT:
            errors.append("license_file %r must be a text resource, not %s" % (lf, resources[lf]))

    if "deps" not in meta:
        return errors + ["schema 2 requires a 'deps' key (empty value = no dependencies)"]

    names = []
    if meta["deps"]:
        for part in meta["deps"].split(","):
            if not _DEP_NAME_RE.match(part):
                errors.append("invalid dependency name %r" % part)
                return errors
            if part in names:
                errors.append("duplicate dependency %r in deps" % part)
                return errors
            names.append(part)
    if len(names) > 32:
        return errors + ["too many dependencies (max 32)"]

    for k in meta:
        if not k.startswith("dep."):
            continue
        rest = k[4:]
        if "." not in rest or rest.startswith("."):
            errors.append("malformed dependency key %r" % k)
            continue
        name, field = rest.split(".", 1)
        if name not in names:
            errors.append("%s refers to an undeclared dependency" % k)
        elif field not in DEP_FIELDS:
            errors.append("unknown dependency field in %r" % k)

    if names:
        try:
            min_api = int(meta.get("min_api", "0"))
        except ValueError:
            min_api = 0
        if min_api < DEPENDENCY_MIN_API:
            errors.append("packages with bundled dependencies require min_api >= %d "
                          "(got %s)" % (DEPENDENCY_MIN_API, meta.get("min_api")))

    sonames = []
    for name in names:
        ver = meta.get("dep.%s.version" % name)
        if ver is None or not _VERSION_RE.match(ver):
            errors.append("dependency %s: missing or malformed version" % name)
        dl = meta.get("dep.%s.license" % name)
        if dl is None:
            errors.append("dependency %s: missing license" % name)
        elif not license_expr_valid(dl):
            errors.append("dependency %s: malformed license %r" % (name, dl))
        sn = meta.get("dep.%s.soname" % name)
        if sn is None or not _SONAME_RE.match(sn) or ".so" not in sn or sn.startswith("."):
            errors.append("dependency %s: soname must be a bare file name containing .so" % name)
        elif sn in sonames:
            errors.append("dependency %s: soname %s already used by another dependency" % (name, sn))
        else:
            sonames.append(sn)
        if resources.get(DEP_RES_PREFIX + name) != RES_BINARY:
            errors.append("dependency %s: missing bundled binary resource %s%s" % (name, DEP_RES_PREFIX, name))

    # ABI list must match the BINARY table exactly (schema 2 only)
    if "abis" in meta:
        listed = []
        for a in meta["abis"].split(","):
            if a not in ABI_NAMES or a in listed:
                errors.append("abis: unknown or duplicate ABI %r" % a)
                return errors
            listed.append(a)
        for b in binaries:
            if b not in listed:
                errors.append("binary for ABI %s is not declared in abis" % b)
        for a in listed:
            if a not in binaries:
                errors.append("abis declares %s but no binary is packaged for it" % a)
    return errors
