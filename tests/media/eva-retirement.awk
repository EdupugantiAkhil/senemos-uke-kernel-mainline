# SPDX-License-Identifier: GPL-2.0-only
# Offline. gawk -v mode=init|session|pair|video -f eva-retirement.awk capture
# Packed ioctl: -v mode=motion -v geometry=1920x1080 -v drain=1 -v handoff=1
# Accept one ordered ftrace block with a single task, function entry,
# device-filtered dma_alloc/dma_free and iommu:unmap. Do not enable
# io_page_fault. A pass concerns ownership only, not image correctness.
function reject(reason) {
    print "Invalid EVA retirement at event " (events+0) ": " reason > "/dev/stderr"
    failed=1
    exit 65
}
function hex(word) {
    sub(/^0x/,"",word)
    if (word !~ /^[[:xdigit:]]{1,16}$/) reject("address format")
    return strtonum("0x" word)
}
function integer(word,prefix) {
    if (index(word,prefix)!=1) reject("field")
    word=substr(word,length(prefix)+1)
    if (word !~ /^[1-9][0-9]{0,9}$/) reject("integer")
    return word+0
}
function intersects(start,end,base,len) {
    return start<base+len && end>base
}
function expect_call(name,slots) {
    call[++required]=name
    before[required]=slots
}
BEGIN {
    # Reverse order of eva_fw_mappings, followed by IPCC and CDSP.
    fixed[1]=0xffa00000; fixed[2]=0xff80f000
    fixed[3]=0xffb00000; fixed[4]=0xfe500000
    split("4096 4096 8192 1048576 1048576 3145728",span)
    split("uke_eva_dma_publish uke_eva_pas_stop uke_eva_power_shutdown " \
          "uke_eva_vpu5_check_dma_idle uke_eva_vpu5_prepare_engine_stop " \
          "uke_eva_pas_retire uke_eva_dma_release uke_eva_power_off",fn)
    split("4194304 3145728 11112448 211200 460800 460800 43520 " \
          "460800 460800 43520 244 1024",size)
    if (mode=="motion") {
        if (drain!="1" || handoff!="1") reject("incomplete motion checks")
        # UKE_EVA_ESTIMATE_MOTION uses padded coherent images internally.
        # Match the configured feature texture and GCE settings for each pair.
        if (geometry=="640x480") { size[4]=211200; image=460800 }
        else if (geometry=="1280x720") { size[4]=231680; image=1413120 }
        else if (geometry=="1920x1080") { size[4]=237824; image=3133440 }
        else if (geometry=="3840x2160") { size[4]=276224; image=12533760 }
        else reject("motion geometry")
        size[5]=size[6]=size[8]=size[9]=image
    } else if (geometry!="") reject("unexpected geometry")
    if (mode=="init") count=split("1",order)
    else if (mode=="session") count=split("2 1",order)
    else if (mode=="pair" || mode=="video" || mode=="motion")
        count=split("5 6 7 8 9 10 11 12 3 4 2 1",order)
    else reject("mode")
    if (drain!="" && drain!="1") reject("drain option")
    if (handoff!="" && (handoff!="1" || !drain)) reject("handoff option")
    if (drain) {
        if (mode!="init") {
            exchange="eva_vpu5_session_exchange"
            expect_call("uke_eva_vpu5_open_session",1)
            expect_call(exchange,2)
            expect_call(exchange,2)
            if (mode!="session") {
                expect_call("uke_eva_vpu5_start_dme",count)
                expect_call(exchange,count)
                expect_call("uke_eva_vpu5_submit_dme",count)
                expect_call("uke_eva_vpu5_submit_dme",count)
                expect_call("uke_eva_vpu5_stop_dme",count)
                expect_call(exchange,count) # FLUSH
                expect_call(exchange,count) # STOP
            }
            expect_call("uke_eva_vpu5_close_session",count)
            expect_call(exchange,count) # RELEASE_ARP
            expect_call(exchange,count) # END
            expect_call("eva_vpu5_idle_state",count)
        }
        expect_call("uke_eva_pas_suspend",count)
    }
}
$1=="scope" {
    if (state || NF!=2) reject("task")
    pid=integer($2,"pid=")
    state=1
    next
}
$1=="start-trace" || $1=="end-trace" {
    if (NF!=1 || state!=($1=="start-trace" ? 1 : 2)) reject("trace markers")
    state++
    next
}
$1=="loss-counters" {
    if (state!=3 || NF!=3 || $2!~/^[1-9][0-9]*$/ || $3!="0") reject("trace loss")
    state++
    next
}
$1=="trace" && $2=="cleaned" {
    if (state!=4 || NF!=2) reject("cleanup")
    state++
    next
}
$1=="faults" {
    if (state!=5 || NF!=2 || $2!="0") reject("fault report")
    state++
    next
}
/Unhandled context fault:|LOST EVENTS/ { reject("fault or lost events") }
state!=2 || /^#/ || !NF { next }
{
    events++
    if ($1!~("-" pid "$") || $2!~/^\[[0-9]+\]$/ || $4!~/^[0-9]+\.[0-9]+:$/ ||
        $4+0<stamp) reject("task or timestamp")
    stamp=$4+0
    irq=substr($3,3,1)
    if (irq!="." && !(irq=="s" && $5=="unmap:")) reject("interrupt context")
}
mode=="motion" && events==1 {
    if ($5!="sm7675_eva_motion_ioctl") reject("missing motion request")
    next
}
handoff && $5=="dev_pm_genpd_set_hwmode" {
    if (!changes && phase==1 && !current && allocated==1) changes=1
    else if (changes==1 && phase==4 && allocated==count) changes=2
    else reject("hardware control order")
    next
}
handoff && phase==1 && !changes && !($5=="unmap:" && irq=="s") {
    reject("missing core handoff")
}
drain && phase==1 && $5~/^(uke_eva_|eva_vpu5_)/ && $5!=fn[2] {
    # A ready firmware needs one sample, a busy peer may need several.
    if ($5=="eva_vpu5_idle_state" && current && call[current]==$5) next
    if (++current>required || $5!=call[current] || allocated!=before[current])
        reject("session order")
    next
}
$5~/^uke_eva_/ {
    if (++phase>8 || $5!=fn[phase]) reject("function order")
    if (phase==1 && allocated!=1) reject("publication")
    if (phase==2 && drain && current!=required) reject("missing drain")
    if (phase==2 && allocated!=count) reject("allocation count at PAS stop")
    if (phase==5 && handoff && changes!=2) reject("missing core takeback")
    if (phase==8 && (released!=count || unmapped!=count || pending || other!=6))
        reject("supplier shutdown before retirement")
    next
}
$5=="dma_alloc:" || $5=="dma_free:" {
    if ($6!="ab00000.qcom,cvp" || $7!="dir=BIDIRECTIONAL" ||
        $8!~/^dma_addr=/ || NF!=9 || pending) reject("DMA event")
    base=hex(substr($8,10))
    bytes=integer($9,"size=")
    if ($5=="dma_alloc:") {
        i=++allocated
        if (i>count || size[i]!=bytes || base%4096 || base<0x4b000000 ||
            base+bytes>0xdb000000 || phase!=(i>1)) reject("allocation")
        for (j=1;j<i;j++)
            if (intersects(base,base+bytes,addr[j],size[j])) reject("overlap")
        addr[i]=base
    } else {
        i=order[++released]
        if (phase!=7 || !i || base!=addr[i] || bytes!=size[i] || other!=(i==1 ? 6 : 4))
            reject("release")
        pending=i
    }
    next
}
$5=="unmap:" {
    if ($6!="IOMMU:" || $7!~/^iova=/ || $8!="-" || NF!=11) reject("unmap record")
    pos=hex(substr($7,6))
    bytes=integer($10,"size=")
    last=pos+bytes
    if (pos%4096 || bytes%4096 || last>0x100000000 || last!=hex($9) ||
        bytes!=integer($11,"unmapped_size=")) reject("unmap span")
    # A softirq can borrow this PID. Only exclude ranges disjoint from
    # the complete allocator aperture and all four fixed mappings.
    if (irq=="s") {
        if (pos<0xdb000000 && last>0x4b000000) reject("IRQ inside aperture")
        for (i=1;i<=4;i++)
            if (intersects(pos,last,fixed[i],span[i])) reject("IRQ on fixed map")
        disjoint++
        next
    }
    if (phase!=7) reject("unmap phase")
    if (pending) {
        if (pos!=addr[pending] || bytes!=4096*int((size[pending]+4095)/4096))
            reject("DMA unmap")
        unmapped++
        pending=0
    } else {
        for (i=1;i<=allocated;i++)
            if (intersects(pos,last,addr[i],size[i])) reject("unexpected overlap")
        if (bytes!=span[++other]) reject("auxiliary span")
        if (other<=4) {
            if (pos!=fixed[other] || released) reject("fixed map")
        } else {
            if (pos<0x4b000000 || last>0xdb000000 || unmapped!=count-1)
                reject("IPCC or DSP range")
            if (other==5) ipcc=pos
            else if (intersects(pos,last,ipcc,span[5])) reject("IPCC and DSP overlap")
        }
    }
    next
}
{ reject("unrecognized event") }
END {
    if (failed) exit 65
    if (state!=6 || phase!=8) reject("incomplete")
    print "PASS",mode,"coherent="unmapped,"other="other,"disjoint_softirq="disjoint+0
}
