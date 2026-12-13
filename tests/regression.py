#!/usr/bin/env python3
"""No third-party Python dependencies. Synthetic graph oracle + supplied real index."""
import argparse, itertools, json, math, pathlib, struct, subprocess, tempfile, time

def fixture(path, edges, extra=()):
    # Index v1 layout from src/index_format.hpp; independent writer for tiny oracle graphs.
    names=sorted({n for a,r,b,w in edges for n in (a,b)}|set(extra)); rels=sorted({r for a,r,b,w in edges})
    ids={n:i for i,n in enumerate(names)}; rs={r:i for i,r in enumerate(rels)}
    e=[(ids[a],rs[r],ids[b],w) for a,r,b,w in edges]; N,M,R=len(names),len(e),len(rels)
    def pack(fmt,rows):return b''.join(struct.pack('<'+fmt,*row) for row in rows)
    strings=b''; so=[0]
    for n in names: strings+=n.encode();so.append(len(strings))
    outs=[[] for _ in names];ins=[[] for _ in names];post=[[] for _ in rels]; masks=[[0,0] for _ in names]
    for a,r,b,w in e:outs[a].append((b,w,r,0));ins[b].append((a,w,r,0));post[r].append((a,b,w));masks[a][0]|=1<<r;masks[b][1]|=1<<r
    def csr(groups,fmt,key):
        offsets=[0];flat=[]
        for group in groups:flat+=sorted(group,key=key);offsets.append(len(flat))
        return pack('Q',[(x,) for x in offsets]),pack(fmt,flat)
    oo,oe=csr(outs,'IfHH',lambda x:(-x[1],x[2],x[0]));io,ie=csr(ins,'IfHH',lambda x:(-x[1],x[2],x[0]));ro,re=csr(post,'IIf',lambda x:(-x[2],x[0],x[1]))
    rt=pack('64sQdfI',[(r.encode(),len(post[i]),sum(x[2] for x in post[i]),max(x[2] for x in post[i]),0) for i,r in enumerate(rels)])
    sections=[b'en\0',rt,pack('Q',[(x,) for x in so]),strings,pack('QQ',masks),oo,oe,io,ie,ro,re];data=bytearray(144);offsets=[]
    for section in sections:
        data+=b'\0'*((-len(data))%8);offsets.append(len(data));data+=section
    data[:144]=struct.pack('<8sII16Q',b'CNETIDX1',1,0,N,M,R,len(strings),3,*offsets);path.write_bytes(data)

def main():
    ap=argparse.ArgumentParser();ap.add_argument('binary');ap.add_argument('--index');ap.add_argument('--baseline');ap.add_argument('--report',default='test-report.json');args=ap.parse_args();report={'tests':[],'real_index':{}}
    def check(name,condition):
        report['tests'].append({'test':name,'pass':bool(condition)});print(('PASS' if condition else 'FAIL'),name);assert condition,name
    def run(index,target,*flags,expected=0,binary=None):
        t=time.perf_counter();p=subprocess.run([binary or args.binary,str(index),target,*flags],capture_output=True,text=True,timeout=120);dt=time.perf_counter()-t
        assert p.returncode==expected,(target,flags,p.returncode,p.stderr,p.stdout[:500]);return (json.loads(p.stdout) if p.stdout else None),dt,p.stderr
    u=lambda n:'/c/en/'+n
    with tempfile.TemporaryDirectory() as td:
        idx=pathlib.Path(td)/'toy.idx'
        raw=[('a','RelatedTo','b',2),('a','UsedFor','z',2),('b','CapableOf','z',2),('a','IsA','k',2),('b','IsA','m',2),('p','RelatedTo','q',2),('p','UsedFor','w',2),('q','CapableOf','w',2),('p','IsA','l',2),('q','IsA','n',2),('c','RelatedTo','d',2),('c','UsedFor','v',2),('d','CapableOf','t',2),('c','IsA','j',2),('d','IsA','h',2),('loop','IsA','loop',2),('a','Weak','b',.25),('p','Weak','q',.25),('a','IsA','a/n',2),('p','IsA','p/n',2),('a/n','RelatedTo','c',2),('f','IsA','g',2),('g','IsA','i',2),('i','IsA','s',2)]
        edges=[(u(a),r,u(b),w) for a,r,b,w in raw]; fixture(idx,edges,[u('empty'),u('empty2'),u('empty3'),u('empty4')]);
        pos,_,_=run(idx,'a:b','--compare','p:q','--min-weight','1');neg,_,_=run(idx,'a:b','--compare','c:d','--min-weight','1');rev,_,_=run(idx,'a:b','--compare','q:p','--min-weight','1');
        check('renamed rooted positive exact',pos['rooted_incidence_isomorphic'] and pos['score']>.99)
        check('correspondence is injective and root-preserving',len(pos['correspondence'])==len({x[1] for x in pos['correspondence']}) and pos['correspondence'][:2]==[[u('a'),u('p')],[u('b'),u('q')]])
        check('same direct label negative rejected by exact baseline',not neg['rooted_incidence_isomorphic'] and pos['score']>neg['score'])
        check('orientation reversal is not silently invariant',not rev['rooted_incidence_isomorphic'] and rev['score']<pos['score'])
        trunc,_,_=run(idx,'a:b','--compare','p:q','--edge-cap','1');check('truncated neighborhoods abstain on exactness',trunc['rooted_incidence_isomorphic'] is None)
        empty,_,_=run(idx,'empty:empty2','--compare','empty3:empty4');check('empty evidence gives zero similarity',empty['score']==0 and not empty['role_evidence'])
        _,_,err=run(idx,'a:b','--include-senses',expected=1);check('ambiguous sense rejected',u('a/n') in err)
        _,_,err=run(idx,'a:b','--rel','Unrecognized',expected=2);check('unknown relation filter rejected', 'unknown relation' in err)
        _,_,err=run(idx,'','--pattern',"'missing' -IsA-> X",expected=1);check('missing literal does not become wildcard','unknown anchored node' in err)
        loop,_,_=run(idx,'','--pattern','X -IsA-> X','--limit','0');check('self loop pattern',loop['matches']==[{'X':u('loop')}])
        # Compare all assignments to an independent brute-force oracle for connected/disconnected/parallel pattern edges.
        for name,pattern,clauses in [('connected','X -IsA-> Y; Y -IsA-> Z',[(0,'IsA',1),(1,'IsA',2)]),('disconnected','X -UsedFor-> Y; Z -CapableOf-> W',[(0,'UsedFor',1),(2,'CapableOf',3)]),('parallel_threshold','X -RelatedTo-> Y; X -Weak-> Y',[(0,'RelatedTo',1),(0,'Weak',1)])]:
            vs=sorted({i for a,r,b in clauses for i in (a,b)});n=max(vs)+1; nodes=sorted({x for a,r,b,w in edges for x in (a,b)});valid={(a,r,b) for a,r,b,w in edges if w>=1};expected={p for p in itertools.permutations(nodes,n) if all((p[a],r,p[b]) in valid for a,r,b in clauses)}
            d,_,_=run(idx,'','--pattern',pattern,'--limit','0','--min-weight','1',expected=0 if expected else 1);actual={tuple(x[v] for v in d['variables']) for x in d['matches']};check('pattern oracle: '+name,actual==expected and len(actual)==len(d['matches']))
        d,_,_=run(idx,'three','--define','three=out:IsA>out:IsA>out:IsA');check('three-hop composition',d['target_edges']==2) # f->s and loop->loop
        d,_,_=run(idx,'both','--define','both=both:RelatedTo|both:RelatedTo');check('both-direction union dedup and symmetry',d['target_edges']==8 and abs(d['target_symmetry']-1)<1e-9 and d['target_avg_weight']==2)
        d,_,_=run(idx,'Weak','--min-weight','1');check('built-in relation weight threshold',d['target_edges']==0)
        # Adversarial case: identical direct labels and per-root edge counts, but different co-incidence grouping.
        adv=pathlib.Path(td)/'adversarial.idx';rr=[('a','RelatedTo','b',2),('a','IsA','h',2),('a','UsedFor','h',2),('p','RelatedTo','q',2),('p','IsA','x',2),('p','UsedFor','y',2)]
        fixture(adv,[(u(a),r,u(b),w) for a,r,b,w in rr]);d,_,_=run(adv,'a:b','--compare','p:q');check('same role histogram, different neighbor grouping',d['direct']==1 and d['roles']==1 and d['bridges']==0 and d['shapes']==0 and not d['rooted_incidence_isomorphic'])
        if args.index:
            real=pathlib.Path(args.index);queries=['brain:computer','eye:camera','map:territory'];rankings=[];old=[]
            for q in queries:
                d,dt,_=run(real,q,'--limit','5');d2,_,_=run(real,q,'--limit','5');check('repeatability '+q,d==d2)
                check('explicit bounded search '+q,d['evaluated']<=d['candidate_budget'] and d['budget_hit']); ranking=[(x['x'],x['y'],x['score']) for x in d['analogies']];rankings.append(ranking);report['real_index'][q]={'elapsed_seconds':dt,'evaluated':d['evaluated'],'budget_hit':d['budget_hit'],'work_budget_hit':d['work_budget_hit'],'query_truncated':d['query_profile']['truncated'],'direct':len(d['query_profile']['direct']),'bridges':len(d['query_profile']['bridges']),'ranking':ranking}
                if args.baseline:
                    o,_,_=run(real,q,'--limit','5',binary=args.baseline);old.append([(x['x'],x['y'],x['score']) for x in o['analogies']]);report['real_index'][q]['baseline']=old[-1]
            check('three distinct top-5 rankings',len({tuple((x,y) for x,y,s in r) for r in rankings})==3)
            if old:check('original collision reproduced',old[0]==old[1]==old[2])
    pathlib.Path(args.report).write_text(json.dumps(report,indent=2)+'\n');print('PASS',len(report['tests']),'checks')
if __name__=='__main__':main()
