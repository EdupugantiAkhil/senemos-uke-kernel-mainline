# SPDX-License-Identifier: GPL-2.0-only
# LC_ALL=C awk -f cliffs-wb-route.awk state-before modes state-after
# Capture two distinct debugfs state snapshots around modetest -a -e -c -p.
# Report connector, CRTC and source plane IDs for a standalone Cliffs test.
# The caller must still check ownership, health, master and atomic admission.
function require(ok) {
    if (!ok) {
        failed = 1
        exit 1
    }
}
function id(s) { return s ~ /^[1-9][0-9]*$/ && s + 0 <= 4294967295 }
function spare(mask) {
    return mask ~ /^0x[0-9a-fA-F]{7}[2367abefABEF]$/
}
function remember(key, value) {
    require(!(key in field))
    field[key] = value
}
BEGIN {
    require(ARGC == 4 && ARGV[1] != ARGV[2] && ARGV[1] != ARGV[3] && ARGV[2] != ARGV[3])
}
FNR == 1 { object = prop = "" }
FILENAME != ARGV[2] {
    if ($0 ~ /^(plane|crtc|connector)\[/) {
        require(NF == 2 && $1 ~ /^(plane|crtc|connector)\[[1-9][0-9]*\]:$/)
        split($1, a, /[][]/)
        require(id(a[2]) && !seen[FILENAME,a[2]]++)
        object = a[1] "/" $2
        remember(FILENAME SUBSEP object, a[2])
    } else if ($1 ~ /^(crtc|fb|enable|active)=/) {
        require(object != "" && $1 != "crtc=crtc-1")
        split($1, a, "=")
        remember(FILENAME SUBSEP object SUBSEP a[1], a[2])
    }
    next
}
/^(Encoders|Connectors|CRTCs|Planes):$/ {
    section = $1
    require(!sections[section]++)
    object = prop = ""
    next
}
# Read the blob before interpreting any numeric rows as object IDs.
prop == "WRITEBACK_PIXEL_FORMATS:" && $1 ~ /^[[:xdigit:]]{8,}$/ && NF == 1 {
    require(blob == 1)
    remember(object SUBSEP prop, tolower($1))
    blob = 0
    prop = ""
    next
}
/^[0-9]+[[:space:]]/ && $2 !~ /:$/ {
    require(id($1) && !listed[$1]++)
    object = prop = ""
    if (section == "Connectors:" && $4 ~ /^Writeback-/) {
        require($4 ~ /^Writeback-[12]$/ && NF == 7 && $2 == "0" && id($7))
        object = $4
        remember(object, $1)
        encoder[object] = $7
    } else if (section == "Connectors:" && $4 == "DP-1") {
        require($2 == "0" && $3 == "disconnected")
        remember($4, $1)
    } else if (section == "Encoders:" && $3 == "Virtual") {
        virtual[$1] = ($2 == "0" && spare($4))
    } else if (section == "CRTCs:" && ++crtcs == 2) {
        require($2 == "0" && $4 == "(0x0)")
        crtc = $1
    } else if (section == "Planes:" && $1 == field[ARGV[1],"plane/plane-1"]) {
        require(NF == 7 && $2 == "0" && $3 == "0" && spare($7))
        object = "source"
        plane = $1
    }
    next
}
object == "source" && $1 == "formats:" {
    for (i = 2; i <= NF; i++)
        if ($i == "XR24")
            rgb = 1
    next
}
object != "" && id($1) && $2 ~ /:$/ {
    prop = $2
    next
}
object == "source" && prop == "type:" && $1 == "enums:" {
    for (i = 2; i <= NF; i++)
        if ($i == "Primary=1")
            primary = 1
    next
}
object != "" && $1 == "value:" {
    if (prop == "WRITEBACK_PIXEL_FORMATS:") {
        require(NF == 1 && !blob)
        blob = 1
    } else if (prop ~ /^(type|WRITEBACK_OUT_FENCE_PTR|WRITEBACK_FB_ID):$/) {
        require(NF == 2)
        remember(object SUBSEP prop, $2)
        prop = ""
    }
}
END {
    if (failed)
        exit 1
    require(id(crtc) && id(plane) && primary && rgb && field["source","type:"] == "1")
    require(id(field["DP-1"]) && encoder["Writeback-1"] != encoder["Writeback-2"])
    for (n = 1; n <= 2; n++) {
        w = "Writeback-" n
        require(id(field[w]) && virtual[encoder[w]])
        require(field[w,"WRITEBACK_OUT_FENCE_PTR:"] == "0" && field[w,"WRITEBACK_FB_ID:"] == "0")
        # SM7675 catalog, little endian FourCCs. Only WB2 offers linear NV12.
        formats = "5852323441523234" (n == 1 ? "4e563132" : "")
        require(field[w,"WRITEBACK_PIXEL_FORMATS:"] == formats)
    }
    for (i = 1; i <= 3; i += 2) {
        f = ARGV[i]
        require(field[f,"crtc/crtc-1"] == crtc && field[f,"plane/plane-1"] == plane)
        require(field[f,"crtc/crtc-1","enable"] == "0" && field[f,"crtc/crtc-1","active"] == "0")
        require(field[f,"plane/plane-1","crtc"] == "(null)" && field[f,"plane/plane-1","fb"] == "0")
        for (n = 0; n <= 2; n++) {
            w = n ? "Writeback-" n : "DP-1"
            require(field[f,"connector/" w] == field[w] && field[f,"connector/" w,"crtc"] == "(null)")
        }
    }
    print field["Writeback-1"], crtc, plane
}
