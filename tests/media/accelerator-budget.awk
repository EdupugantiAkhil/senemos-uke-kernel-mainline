# SPDX-License-Identifier: GPL-2.0-only
# Compare measured mean power, mean frequency and highest occupied bin.
# A positive result applies to these two sampled windows only.
function reject(reason) {
    print "Invalid measurement: " reason > "/dev/stderr"
    failed=1
    exit 65
}
function absolute(x) { return x<0 ? -x : x }
function compare(key, value) {
    if (ARGIND==1) ref[key]=value
    else {
        printf "%s baseline=%.6f candidate=%.6f\n",key,ref[key],value
        if (value>ref[key]) raised=1
    }
}
BEGIN { split("policy0 policy3 policy7 gpu",domains) }
FNR==1 {
    if ($1!="WINDOW" || NF!=6 || $2!~/^[a-z0-9._-]{1,64}$/ ||
        $3!~/^[a-f0-9]{64}$/ || $5!~/^[1-9][0-9]*$/ || $6!~/^[1-9][0-9]*$/ ||
        $6<30 || $6>1800 || (ARGIND==2 && ($0!=header || !complete)))
        reject("workload, boot or duration")
    header=$0; hz=$5; seconds=$6
    samples=conditions=complete=closing=weighted=0
    delete start; delete total; delete product; delete peak
    next
}
complete { reject("trailing records") }
$1=="START" || $1=="STOP" {
    if (NF!=4 || $2!~/^(policy[037]|gpu)$/ || $3!~/^[1-9][0-9]{0,9}$/ ||
        $4!~/^[0-9]{1,14}$/) reject("invalid frequency record")
    k=$2 SUBSEP $3
    if ($1=="START") {
        if (samples || conditions || k in start || (ARGIND==2 && !(k in bins)))
            reject("inconsistent frequency table")
        if (ARGIND==1) bins[k]=1
        start[k]=$4
    } else {
        closing=1
        if (samples!=seconds+1 || !(k in start) || $4<start[k]) reject("counter reset")
        t=$4-start[k]
        delete start[k]
        total[$2]+=t
        product[$2]+=t*$3
        if (t && $3>peak[$2]) peak[$2]=$3+0
        if (ARGIND==2) delete bins[k]
    }
    next
}
$1=="CONDITION" {
    if (NF!=3 || closing || conditions!=samples || $2!~/^[0-9]+$/ || $3!~/^-?[0-9]+$/)
        reject("display or temperature")
    if (!conditions && ARGIND==1) { light=$2; temp=$3 }
    if ($2!=light || absolute($3-temp)>10) reject("brightness or temperature drift")
    conditions++
    next
}
$1=="DISCHARGE_SAMPLE" {
    if ($2!~/[.][0-9]{2}$/ || $3!~/[.][0-9]{2}$/ || closing || conditions!=samples+1 || $3-$2>0.25) reject("sample ordering or latency")
    now=int(($2+$3)*100+0.5)
    power=-$4
    if (!samples) {
        if (ARGIND==2 && now<=last) reject("overlap")
        first=now
    } else weighted+=(power+previous)*(now-last)
    samples++
    previous=power; last=now
    next
}
$0=="END" {
    span=(last-first)/200
    if (length(start) || !closing || samples!=conditions || span+0.01<seconds ||
        span>seconds*1.05 || (ARGIND==2 && (length(bins) || absolute(span-duration)>duration*0.01)))
        reject("incomplete or unequal coverage")
    duration=span
    compare("mean_watts",weighted/(2*(last-first))/1000000)
    for (i=1;i<=4;i++) {
        d=domains[i]
        if (!(total[d]>0) || absolute(total[d]/(d=="gpu"?1000:hz)-span)>0.5)
            reject("incomplete " d " residency")
        compare(d "_mean_hz",product[d]/total[d])
        compare(d "_peak_hz",peak[d])
    }
    complete=1
    next
}
{ reject("unknown record") }
END {
    if (failed) exit 65
    if (ARGIND!=2 || !complete) reject("missing window")
    if (raised) exit 1
}
