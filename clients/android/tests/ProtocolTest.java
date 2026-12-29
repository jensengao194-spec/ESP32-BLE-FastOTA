package org.fastota.client;

import java.util.Arrays;
import java.util.Base64;
import java.util.Random;
import java.util.zip.Inflater;
import java.nio.charset.StandardCharsets;
import static org.fastota.client.Protocol.*;

/** Executable host tests. Fixtures are synthetic and are never flashed. */
public final class ProtocolTest {
    static int checks;
    static void check(boolean condition) {
        checks++;
        if (!condition) throw new AssertionError("check "+checks);
    }
    static void rejects(Fault fault,Runnable r) {
        try { r.run(); throw new AssertionError("accepted "+fault); }
        catch (Invalid e) { check(e.fault==fault); }
    }
    static void copy(byte[] to,int at,byte[] src) { System.arraycopy(src,0,to,at,src.length); }
    static byte[] makeImage(boolean random) {
        return makeImage(random,16384);
    }
    static byte[] makeImage(boolean random,int size) {
        byte[] b=new byte[32+size+16+32];
        if (random) new Random(42).nextBytes(b);
        Arrays.fill(b,0,112,(byte)0);
        b[0]=(byte)0xe9; b[1]=1; b[12]=5; b[23]=1;
        put(b,28,size); put(b,32,0xabcd5432);
        b[48]='1';
        copy(b,80,"fastota_demo".getBytes(StandardCharsets.US_ASCII));
        int x=0xef;
        for (int i=32;i<32+size;i++) x^=b[i];
        b[b.length-33]=(byte)x;
        copy(b,b.length-32,sha(b,b.length-32));
        return b;
    }
    static byte[] patch(Image img,boolean compact,int source,int count,int data) {
        byte[] rec=new byte[6+data];
        put(rec,0,source);
        rec[4]=(byte)count; rec[5]=(byte)(count>>8);
        return sidecar(img,compact,rec);
    }
    static byte[] sidecar(Image img,boolean compact,byte[] rec) {
        byte[] z=zlib(rec);
        byte[] p=new byte[100+z.length];
        copy(p,0,(compact?"DP02":"DP01").getBytes(StandardCharsets.US_ASCII));
        copy(p,4,img.hash);
        put(p,68,img.raw.length);
        System.arraycopy(z,4,p,104,z.length-4);
        sign(p);
        return p;
    }
    static byte[] xzSidecar(Image img) {
        byte[] stream=Base64.getDecoder().decode(
                "/Td6WFoAAAFpIt42BMCFAdCAASEBEgAAAAAAAMqkTgvgQE8AfV0AdIA8GglXMxhyNXfwWcECpbDTsREWA9TxnEZgklYDTjzJmOhGGq6YlqiCERO4gGoCHxbVPxzpPXmscv2rVtuYNcUDNc54XRj+dhKtJzJLdD/maevaMalCg3NikMc6zeKX2tj2tpf8dY6aQQtmiQ7b6+wR3s/xSZ9iBqYngAAAAAAAoq31zwABnQHQgAEAqGu3gT4wDYsCAAAAAAFZWg==");
        byte[] wire=new byte[4+stream.length];
        put(wire,0,img.raw.length);
        System.arraycopy(stream,0,wire,4,stream.length);
        byte[] p=new byte[68+wire.length];
        copy(p,0,"XZ01".getBytes(StandardCharsets.US_ASCII));
        copy(p,4,img.hash);
        System.arraycopy(wire,0,p,68,wire.length);
        copy(p,36,sha(wire,wire.length));
        return p;
    }
    static void resign(byte[] p) {
        byte[] wire=Arrays.copyOfRange(p,68,p.length);
        copy(p,36,sha(wire,wire.length));
    }
    static void sign(byte[] p) { copy(p,36,sha(Arrays.copyOfRange(p,68,p.length),p.length-68)); }
    static Plan choosePatch(Image img,byte[] p) {
        return choose(img,img.product,65536,false,new byte[32],true,p);
    }
    static Status status(int total,int ack,int window) {
        byte[] p=new byte[20];
        p[0]=1; p[1]=RECEIVE; p[3]=(byte)window;
        put(p,4,ack); put(p,8,total); put(p,12,0x1f0000);
        p[16]=(byte)243; p[19]=(byte)0xc3;
        return new Status(p);
    }
    static void windows(boolean fast) {
        int length=100000;
        Window w=new Window(new byte[length],fast);
        check(w.next()==null);
        int limit=fast?64:32;
        w.update(status(length,0,255),247);
        int payload=fast?243:240;
        for (int i=0;i<limit;i++) {
            byte[] p=w.next();
            check(p.length==244 && (fast?(p[0]&255)==i:u32(p,0)==w.sent));
            w.accepted(p.length);
        }
        check(w.next()==null);
        check(!w.creditStalled(299,500) && w.creditStalled(300,500)==fast);
        check(!w.creditStalled(310,10) && !w.creditStalled(850,1000));
        w.update(status(length,payload-1,255),247);
        check(w.next()==null);
        w.update(status(length,payload,255),247);
        check(w.next()!=null);
        check(!w.creditStalled(420,450));
        w.update(status(length,0,1),247);
        check(w.ack==payload && w.next()!=null);
        rejects(Fault.ACK,()->w.update(status(length,w.sent+1,4),247));
        rejects(Fault.ACK,()->w.update(status(length-1,w.sent,4),247));
        for (int i=limit;w.sent<length;i++) {
            w.update(status(length,w.sent,1),23);
            byte[] packet=w.next();
            check(packet.length<=20 && (fast?(packet[0]&255)==(i&255):u32(packet,0)==w.sent));
            w.accepted(packet.length);
            check(w.next()==null);
        }
        check(!w.creditStalled(430,800));
        check(!w.canCommit(false) && w.canCommit(true)==fast);
        check(!w.acknowledgeFinish(status(length,length-1,1)) && w.ack<length);
        rejects(Fault.ACK,()->w.acknowledgeFinish(status(length+1,length+1,1)));
        if (fast) {
            for (int state:new int[]{RECEIVE,VERIFY,READY}) {
                byte[] report=new byte[20];
                report[0]=1; report[1]=(byte)state; report[3]=64; report[19]=(byte)0xc3;
                put(report,4,length); put(report,8,length); put(report,12,0x1f0000);
                report[16]=(byte)0xee; report[17]=1;
                Status finalAck=new Status(report);
                check(w.acknowledgeFinish(finalAck) && w.ends.isEmpty());
                check(committedReady(finalAck,length)==(state==READY));
            }
        }
        w.update(status(length,length,1),23);
        check(w.canCommit(false) && w.canCommit(true));
        check(w.ack==length && w.ends.isEmpty());
    }
    static void reverse() {
        RadioHistory fresh=new RadioHistory(null,1000);
        byte[] old=new Handoff().request(java.util.UUID.randomUUID());
        check(old.length==18 && fresh.choose()==0 && fresh.request(old,false).length==19);
        check(fresh.record(0,700000,5000,1000)==null);
        check(fresh.record(255,1550184,10600,1000)==null);
        String full=fresh.record(0,1550184,11200,1000);
        RadioHistory next=new RadioHistory(full,1010);
        check(next.choose()==1 && (next.request(old,false)[18]&255)==161);
        check((next.request(old,true)[18]&255)==177 && old.length==18);
        RadioHistory trained=new RadioHistory(next.record(1,1550184,10700,1050),1100);
        check(trained.choose()==1);
        int prior=trained.rates[1];
        String dipped=trained.record(1,1550184,11250,1110);
        check(new RadioHistory(dipped,1111).choose()==1);
        check(trained.rates[1]==(3*prior+1550184000/11250+2)/4);
        for (int i=0;i<8;i++) trained.record(1,1550184,12000,1120+i);
        check(trained.choose()!=1);
        check(new RadioHistory(full,RadioHistory.TTL+1001).choose()==0);
        check(new RadioHistory(full,999).choose()==0);
        check(new RadioHistory("broken",1000).choose()==0);
        check(new RadioHistory("5,999999,1,0,0",1000).choose()==0);
        check(new RadioHistory("5,149000,0,0,0",1000).choose()==0);
        check(new RadioHistory("5,140000,142000,0,0",1000).choose()==0);
        check(new RadioHistory("5,133000,122000,0,0",1000).choose()==2);
        check(new RadioHistory("5,133000,122000,131000,0",1000).choose()==3);
        check(new RadioHistory("5,133000,122000,131000,144000",1000).choose()==3);
        byte[] actualMap=new byte[68];
        actualMap[67]=(byte)255;
        check(RadioHistory.applied(actualMap)==255);
        actualMap[67]=2;
        check(RadioHistory.applied(actualMap)==2);
        try { RadioHistory.applied(new byte[67]); throw new AssertionError(); }
        catch (Invalid expected) { check(expected.fault==Fault.STATUS); }
        actualMap[67]=4;
        try { RadioHistory.applied(actualMap); throw new AssertionError(); }
        catch (Invalid expected) { check(expected.fault==Fault.STATUS); }
        check(initialRetryMs(62,0,true)==250 && initialRetryMs(62,1,true)==500);
        check(initialRetryMs(62,2,true)==0 && initialRetryMs(62,-1,true)==0);
        check(initialRetryMs(62,0,false)==0 && initialRetryMs(133,0,true)==0);
        check(initialRetryMs(0,0,true)==0 && initialRetryMs(8,0,true)==0);
        check(serviceId(1).toString().equals("fbb10001-29dc-4d46-b1f4-6c527632b45d"));
        check(serviceId(17).toString().equals("fbb10011-29dc-4d46-b1f4-6c527632b45d"));
        byte[] p=new byte[99];
        copy(p,0,"RB01".getBytes(StandardCharsets.US_ASCII));
        p[4]=1; p[23]=(byte)0xc3; put(p,16,0x1f0000);
        copy(p,24,"FT01".getBytes(StandardCharsets.US_ASCII));
        p[28]=6; p[30]=p[31]=2; p[32]=(byte)251;
        copy(p,34,"fastota_xmcd".getBytes(StandardCharsets.US_ASCII));
        p[66]=1;
        Arrays.fill(p,67,99,(byte)0xab);
        BulkInfo target=new BulkInfo(p);
        check(target.product.equals("fastota_xmcd") && target.base.length==32 &&
                target.dle==251 && target.tx==2 && target.rx==2 && target.interval==6);
        for (int i:new int[]{0,4,23,24,66}) {
            byte[] broken=p.clone();
            broken[i]^=1;
            rejects(Fault.STATUS,()->new BulkInfo(broken));
        }
        byte[] broken=p.clone(); broken[65]=1;
        rejects(Fault.PRODUCT,()->new BulkInfo(broken));
        for (int n:new int[]{0,66,67,98,100}) rejects(Fault.STATUS,()->new BulkInfo(Arrays.copyOf(p,n)));
        for (int i:new int[]{5,6,16,22,34,67}) {
            byte[] other=p.clone();
            other[i]^=1;
            check(!target.sameTarget(new BulkInfo(other)));
        }
        p[28]=25;
        check(target.sameTarget(new BulkInfo(p)));
        p[66]=0;
        BulkInfo noBase=new BulkInfo(Arrays.copyOf(p,67));
        check(noBase.base==null && !noBase.sameTarget(target));
        for (boolean disconnectFirst:new boolean[]{true,false}) {
            Handoff h=new Handoff();
            rejects(Fault.STATUS,h::confirm);
            check(!h.requested() && !h.attach() && !h.subscribe(true,true));
            java.util.UUID id=java.util.UUID.fromString("00112233-4455-6677-8899-aabbccddeeff");
            check(hex(h.request(id)).equals("0900112233445566778899AABBCCDDEEFF06"));
            rejects(Fault.STATUS,()->h.request(id));
            rejects(Fault.STATUS,h::closed);
            check(!h.subscribe(true,true) && !h.attach());
            h.confirm();
            check(h.expectingPeer() && !h.subscribe(false,true) && !h.subscribe(true,false));
            if (disconnectFirst) h.closed();
            check(!h.attach() && h.subscribe(true,true) && !h.subscribe(true,true));
            if (!disconnectFirst) { check(!h.attach()); h.closed(); }
            check(h.attach() && !h.attach());
        }
    }
    public static void main(String[] args) throws Exception {
        reverse();
        Image big=new Image(makeImage(false,65536));
        byte[] preview=finishHeader(big,10,true,137);
        check(preview.length==134 && u32(preview,18)==big.raw.length);
        int minimum=512*1024;
        check(canPair(true,XZ01,minimum,157,134));
        check(!canPair(false,XZ01,minimum,157,134) && !canPair(true,6,minimum,157,134));
        check(!canPair(true,XZ01,minimum-1,157,134) && !canPair(true,XZ01,minimum,156,134));
        check(!canPair(true,XZ01,minimum,157,18));
        check(canPairShort(true,true,XZ01,128*1024,157,134));
        check(canPairShort(true,true,XZ01,minimum-1,157,134));
        check(!canPairShort(true,true,XZ01,minimum,157,134));
        check(!canPairShort(true,true,XZ01,128*1024-1,157,134));
        check(!canPairShort(false,true,XZ01,minimum-1,157,134));
        check(!canPairShort(true,true,ZL01,minimum-1,157,134));
        check(!canPairShort(true,true,XZ01,minimum-1,156,134));
        check(!canPairShort(true,false,XZ01,minimum-1,157,134));
        check(!canPairShort(true,true,XZ01,minimum-1,157,18));
        byte[] lead=new byte[20];
        lead[0]=(byte)0x8a;
        put(lead,1,minimum);
        copy(lead,5,Arrays.copyOf(big.hash,15));
        byte[] paired=pairedHeader(lead,preview);
        check(paired.length==154 && (paired[0]&255)==0x8b && (lead[0]&255)==0x8a);
        check(Arrays.equals(Arrays.copyOfRange(paired,1,20),Arrays.copyOfRange(lead,1,20)));
        check(Arrays.equals(Arrays.copyOfRange(paired,20,154),preview));
        byte[] shorter=lead.clone();
        put(shorter,1,minimum-1);
        check((pairedHeader(shorter,preview)[0]&255)==0x8c);
        put(shorter,1,128*1024);
        check((pairedHeader(shorter,preview)[0]&255)==0x8c);
        put(shorter,1,128*1024-1);
        rejects(Fault.STATUS,()->pairedHeader(shorter,preview));
        rejects(Fault.STATUS,()->pairedHeader(lead,finishHeader(big.hash)));
        rejects(Fault.STATUS,()->pairedHeader(new byte[20],preview));
        check(Arrays.equals(Arrays.copyOfRange(preview,22,134),Arrays.copyOf(big.raw,112)));
        check(finishHeader(big,6,true,137).length==134);
        check(finishHeader(big,10,true,136).length==18);
        check(finishHeader(big,8,true,247).length==18);
        check(finishHeader(big,10,false,247).length==18);
        Image img=new Image(makeImage(false));
        check(img.product.equals("fastota_demo") && img.version.equals("1"));
        for (int i:new int[]{0,1,12,23,28,32,48,80,115,img.raw.length-1}) {
            byte[] b=img.raw.clone();
            b[i]^=1;
            rejects(i==b.length-1?Fault.HASH:i>=48?Fault.CHECKSUM:Fault.IMAGE,()->new Image(b));
        }
        byte[] shortDescriptor=img.raw.clone();
        put(shortDescriptor,28,80);
        rejects(Fault.IMAGE,()->new Image(shortDescriptor));
        byte[] shortImage=Arrays.copyOf(img.raw,img.raw.length-1);
        rejects(Fault.IMAGE,()->new Image(shortImage));
        rejects(Fault.PRODUCT,()->choose(img,"other",65536,true,null,false,null));
        rejects(Fault.SIZE,()->choose(img,img.product,4096,true,null,false,null));
        Plan z=choose(img,img.product,img.raw.length,true,null,false,null);
        check(z.mode==ZL01 && u32(z.wire,0)==img.raw.length);
        Inflater inf=new Inflater();
        inf.setInput(z.wire,4,z.wire.length-4);
        byte[] out=new byte[img.raw.length];
        check(inf.inflate(out)==out.length && Arrays.equals(img.raw,out) && inf.finished());
        inf.end();
        check(choosePatch(img,null).mode==RAW);
        Image randomImage=new Image(makeImage(true));
        Plan automatic=choose(randomImage,img.product,65536,true,null,false,null);
        check(automatic.wire.length==Math.min(randomImage.raw.length,randomImage.compressed.length));
        byte[] fxz=xzSidecar(img);
        Plan xz=choose(img,img.product,65536,false,null,true,true,Selection.AUTO,fxz);
        check(xz.mode==XZ01 && Arrays.equals(xz.wire,Arrays.copyOfRange(fxz,68,fxz.length)));
        check(xz.wire.length<img.raw.length);
        byte[] xzBegin=start(xz,img.hash,false);
        check((xzBegin[0]&255)==XZ01 && u32(xzBegin,1)==xz.wire.length);
        check((start(xz,img.hash,true)[0]&255)==(XZ01|128));
        Plan preferZlib=choose(img,img.product,65536,true,null,true,true,Selection.AUTO,fxz);
        check(preferZlib.mode==ZL01 && preferZlib.skipped==Fault.LARGER);
        Plan fullXz=choose(img,img.product,65536,false,null,true,true,Selection.FULL,fxz);
        check(fullXz.mode==XZ01);
        Plan noXz=choose(img,img.product,65536,true,null,true,false,Selection.AUTO,fxz);
        check(noXz.mode==ZL01 && noXz.skipped==Fault.UNSUPPORTED);
        rejects(Fault.MODE,()->choose(img,img.product,65536,true,null,true,true,Selection.DELTA,fxz));
        rejects(Fault.SIDECAR,()->choose(img,img.product,65536,true,new byte[32],true,true,Selection.DELTA,null));
        byte[] badXzFlag=fxz.clone();
        badXzFlag[68+4+7]=4;
        resign(badXzFlag);
        Plan flagFallback=choose(img,img.product,65536,true,null,true,true,Selection.AUTO,badXzFlag);
        check(flagFallback.mode==ZL01 && flagFallback.skipped==Fault.XZ);
        byte[] badXzMagic=fxz.clone();
        badXzMagic[68+4]^=1;
        resign(badXzMagic);
        check(choose(img,img.product,65536,true,null,true,true,Selection.AUTO,badXzMagic).skipped==Fault.XZ);
        byte[] badXzHeaderCrc=fxz.clone();
        badXzHeaderCrc[68+4+8]^=1;
        resign(badXzHeaderCrc);
        check(choose(img,img.product,65536,true,null,true,true,Selection.AUTO,badXzHeaderCrc).skipped==Fault.XZ);
        byte[] badXzBlockCrc=fxz.clone();
        badXzBlockCrc[68+4+168]^=1;
        resign(badXzBlockCrc);
        check(choose(img,img.product,65536,true,null,true,true,Selection.AUTO,badXzBlockCrc).skipped==Fault.XZ);
        byte[] badTargetHash=fxz.clone();
        badTargetHash[4]^=1;
        check(choose(img,img.product,65536,true,null,true,true,Selection.AUTO,badTargetHash).skipped==Fault.HASH);
        byte[] badWireHash=fxz.clone();
        badWireHash[36]^=1;
        check(choose(img,img.product,65536,true,null,true,true,Selection.AUTO,badWireHash).skipped==Fault.HASH);
        byte[] badWireSize=fxz.clone();
        badWireSize[68]^=1;
        resign(badWireSize);
        check(choose(img,img.product,65536,true,null,true,true,Selection.AUTO,badWireSize).skipped==Fault.SIZE);
        byte[] damagedWire=fxz.clone();
        damagedWire[68+4+30]^=1;
        check(choose(img,img.product,65536,true,null,true,true,Selection.AUTO,damagedWire).skipped==Fault.HASH);
        int n=img.raw.length;
        byte[] dp1=patch(img,false,0,n,n);
        byte[] literal=patch(img,true,-1,n,n);
        byte[] dp2=patch(img,true,0x80000000,n,0);
        Plan fullIgnoresDelta=choose(img,img.product,65536,true,new byte[32],true,true,Selection.FULL,dp2);
        check(fullIgnoresDelta.mode!=DP02 && fullIgnoresDelta.skipped==null);
        check(choose(img,img.product,65536,true,new byte[32],true,true,Selection.DELTA,dp2).mode==DP02);
        check(choosePatch(img,dp1).mode==DP01);
        check(choosePatch(img,literal).mode==DP02);
        Plan small=choosePatch(img,dp2);
        check(small.mode==DP02 && Arrays.equals(small.wire,Arrays.copyOfRange(dp2,68,dp2.length)));
        check(choose(img,img.product,65536,true,null,true,dp2).skipped==Fault.BASE);
        check(choose(img,img.product,65536,true,new byte[32],false,dp2).skipped==Fault.UNSUPPORTED);
        byte[] first=start(small,img.hash,true),second=finishHeader(img.hash);
        check(first.length==20 && (first[0]&255)==136 && u32(first,1)==small.wire.length);
        check(second.length==18 && second[0]==2);
        check(Arrays.equals(Arrays.copyOfRange(first,5,20),Arrays.copyOf(img.hash,15)));
        check(Arrays.equals(Arrays.copyOfRange(second,1,18),Arrays.copyOfRange(img.hash,15,32)));
        for (int i:new int[]{4,35,36,67,100,104}) {
            byte[] p=dp2.clone(); p[i]^=1;
            check(choosePatch(img,p).skipped==Fault.HASH);
        }
        byte[] wrongSize=dp2.clone(); wrongSize[68]^=1; sign(wrongSize);
        check(choosePatch(img,wrongSize).skipped==Fault.SIZE);
        byte[] oversized=Arrays.copyOf(dp2,img.raw.length+68); sign(oversized);
        check(choosePatch(img,oversized).skipped==Fault.LARGER);
        byte[] wrong=dp2.clone(); wrong[103]=1; sign(wrong);
        check(choosePatch(img,wrong).skipped==Fault.BASE);
        byte[] extra=Arrays.copyOf(dp2,dp2.length+1); sign(extra);
        check(choosePatch(img,extra).skipped==Fault.PATCH);
        byte[] truncated=Arrays.copyOf(dp2,dp2.length-1); sign(truncated);
        check(choosePatch(img,truncated).skipped==Fault.PATCH);
        for (byte[] bad:new byte[][]{patch(img,true,0x8000ffff,n,0),patch(img,true,0,0,0),
                patch(img,false,0x80000000,n,0),patch(img,false,0,n,n-1),
                patch(img,true,0x80000000,n+1,0),patch(img,true,0x80000000,n-1,0),
                patch(img,true,-1,n,0),patch(img,true,0x80000000,n,1)}) {
            check(choosePatch(img,bad).skipped==Fault.PATCH);
        }
        byte[] many=new byte[8193*6];
        for (int i=0;i<many.length;i+=6) { many[i+3]=(byte)128; many[i+4]=2; }
        check(choosePatch(img,sidecar(img,true,many)).skipped==Fault.PATCH);
        rejects(Fault.STATUS,()->new Status(new byte[19]));
        rejects(Fault.STATUS,()->status(4,5,1));
        rejects(Fault.STATUS,()->status(4,0,0));
        check(committedReady(stateStatus(READY,0,100,100),100));
        check(!committedReady(stateStatus(READY,0,100,99),100));
        check(!committedReady(stateStatus(READY,1,100,100),100));
        check(!committedReady(stateStatus(ERROR,5,100,100),100));
        check(!committedReady(stateStatus(VERIFY,0,100,100),100));
        windows(true); windows(false);
        System.out.println("FastOTA protocol checks passed: "+checks);
    }
    static Status stateStatus(int state,int error,int total,int ack) {
        byte[] p=new byte[20];
        p[0]=1; p[1]=(byte)state; p[2]=(byte)error; p[3]=1;
        put(p,4,ack); put(p,8,total); put(p,12,0x1f0000);
        p[16]=(byte)243; p[19]=(byte)0xc3;
        return new Status(p);
    }
}
