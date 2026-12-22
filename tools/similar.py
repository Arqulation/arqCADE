#!/usr/bin/env python3
# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""Looks for code taken over as it was: similar.py ours,ours,... theirs,theirs,...

Lists lines of 20 characters or more that are the same but for spaces, runs of 18 words of code that are the same, runs of
45 that are the same with every name blanked, and comments with 8 words in a row in common.
"""
import re,sys,glob
ours=sys.argv[1].split(','); theirs=sys.argv[2].split(',')
def code(p):
    s=open(p,errors='replace').read()
    return re.sub(r'//[^\n]*|/\*.*?\*/',lambda m:'\n'*m.group().count('\n'),s,flags=re.S)
def comments(p):
    s=open(p,errors='replace').read(); return [re.sub(r'\W+',' ',c).strip().lower() for c in re.findall(r'//[^\n]*|/\*.*?\*/',s,flags=re.S)]
def lines(p): return [(i+1,re.sub(r'\s+','',l)) for i,l in enumerate(code(p).split('\n'))]
tok=re.compile(r'[A-Za-z_]\w*|0[xX][0-9a-fA-F]+|\d+|"[^"]*"|\S')
def toks(p,blind):
    out=[]
    for i,l in enumerate(code(p).split('\n')):
        for t in tok.findall(l):
            out.append((i+1,'I' if blind and re.match(r'[A-Za-z_]',t) and t not in('if','for','while','return','switch','case','break','else') else t))
    return out
T={}
for p in theirs:
    for i,l in lines(p):
        if len(l)>=20: T.setdefault(l,(p,i))
for p in ours:
    hit=[(i,l,T[l]) for i,l in lines(p) if len(l)>=20 and l in T]
    print(p,'identical lines (20+ chars):',len(hit))
    for h in hit[:12]: print('   ',h[0],h[1][:90],h[2][0].split('/')[-1],h[2][1])
for blind,N in((False,18),(True,45)):
    S={}
    for p in theirs:
        t=toks(p,blind)
        for i in range(len(t)-N): S.setdefault(tuple(x[1] for x in t[i:i+N]),(p,t[i][0]))
    for p in ours:
        t=toks(p,blind); last=-1; res=[]
        for i in range(len(t)-N):
            k=tuple(x[1] for x in t[i:i+N])
            if k in S and i>last:
                j=i
                while j<len(t)-N and tuple(x[1] for x in t[j:j+N]) in S: j+=1
                res.append((t[i][0],t[min(j+N,len(t)-1)][0],j-i+N,S[k])); last=j+N
        print(p,'runs of',N,'tokens','(names blanked)' if blind else '',len(res),[(a,b,n,s[0].split('/')[-1],s[1]) for a,b,n,s in res[:8]])
W={}
for p in theirs:
    for c in comments(p):
        w=c.split()
        for i in range(len(w)-7): W[tuple(w[i:i+8])]=p
for p in ours:
    n=0
    for c in comments(p):
        w=c.split()
        for i in range(len(w)-7):
            if tuple(w[i:i+8]) in W and 'copyright' not in c and 'spdx' not in c: n+=1; print('   comment',p,' '.join(w[i:i+8])); break
