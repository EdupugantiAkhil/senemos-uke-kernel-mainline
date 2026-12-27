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
# Read output completions, not input submissions or configured caps. The
# sampling midpoints are in 1/200 s and the producer uses CLOCK_BOOTTIME us.
function delivered(file,    line,read_rc,f,n,count,drained,begin,end,seq,pts,done,prior,delta,period) {
    begin=first*5000
    end=last*5000
    period=1000000/60
    if ((getline line < file)!=1 || split(line,f)!=5 || f[1]!="OUTPUT" ||
        ("@" f[2])!=("@" workload) || ("@" f[3])!=("@" boot) ||
        f[4]!~/^(1920x1080|3840x2160)$/ || f[5]!~/^60$/ ||
        (ARGIND==2 && frame_header!=line))
        reject("frame identity or geometry")
    frame_header=line
    while ((read_rc=(getline line < file))>0) {
        if (drained) reject("trailing frame data")
        n=split(line,f)
        if (n==2 && f[1]=="DRAINED" && f[2]~/^[1-9][0-9]{0,5}$/ && f[2]==count) {
            drained=1
            continue
        }
        if (n!=4 || f[1]!="FRAME" || f[2]!~/^[0-9]{1,10}$/ ||
            f[3]!~/^[0-9]{1,15}$/ || f[4]!~/^[1-9][0-9]{0,14}$/)
            reject("frame record")
        if (!count) {
            seq=f[2]+0
            pts=f[3]+0
            prior=begin
        }
        done=f[4]+0
        delta=done-prior
        if (f[2]!=seq+count || absolute((f[3]-pts)*60-count*1000000)>=60 ||
            done<begin || done>=end || (count && delta<=0) ||
            delta>(count ? 2 : 1)*period+1)
            reject("missing, duplicate or late output")
        prior=done
        count++
    }
    close(file)
    if (read_rc<0 || !drained || end-prior>period+1 ||
        absolute(count*1000000-(end-begin)*60)>=1000000)
        reject("incomplete 60 fps coverage")
    return count
}
BEGIN { split("policy0 policy3 policy7 gpu",domains) }
FNR==1 {
    if ($1!="WINDOW" || NF!=6 || $2!~/^[a-z0-9._-]{1,64}$/ ||
        $3!~/^[a-f0-9]{64}$/ || $5!~/^[1-9][0-9]*$/ || $6!~/^[1-9][0-9]*$/ ||
        $6<30 || $6>1800 || (ARGIND==2 && ($0!=header || !complete)))
        reject("workload, boot or duration")
    header=$0; workload=$2; boot=$3; hz=$5; seconds=$6
    samples=conditions=complete=closing=weighted=0
    limits=0
    delete start; delete total; delete product; delete peak
    next
}
complete { reject("trailing records") }
$1=="LIMIT" {
    if (NF!=6 || limits>=8 || $2!=(limits<4 ? "START" : "STOP") ||
        $3!=domains[1+limits%4] || $4!~/^[a-zA-Z0-9_-]+$/ ||
        $5!~/^[0-9]{1,10}$/ || $6!~/^[1-9][0-9]{0,9}$/ || $5>$6 ||
        length(start) || (limits<4 ? samples : !closing))
        reject("invalid policy snapshot")
    setting=$4 " " $5 " " $6
    if (ARGIND==1 && limits<4) policies[$3]=setting
    else if (policies[$3]!=setting) reject("governor or frequency limits changed")
    limits++
    next
}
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
    if ((video || limits || length(policies)) && limits!=8)
        reject("incomplete policy coverage")
    if (length(start) || !closing || samples!=conditions || span+0.01<seconds ||
        span>seconds*1.05 || (ARGIND==2 && (length(bins) || absolute(span-duration)>duration*0.01)))
        reject("incomplete or unequal coverage")
    duration=span
    if (video) {
        frames=delivered(FILENAME ".frames")
        printf "output_frames=%d fps=%.6f\n",frames,frames/span
        compare("joules_per_frame",weighted/400000000/frames)
    }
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
