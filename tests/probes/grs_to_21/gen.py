import re,sys
p,out=sys.argv[1:]
t=open(p+'/rtcore.h',errors='replace').read().replace('\r','')
t=re.sub(r'//[^\n]*','',t)
S=['RtMaterial','RtLight','RtCamera','RtScene']
o=['#include <windows.h>','#include <stddef.h>','#include <stdio.h>','#include "grscene.h"','int main(){']
for s in S:
    b=re.search(r'\nstruct '+s+r'\s*\n\{(.*?)\n\};',t,re.S).group(1)
    o.append('printf("S %s %%d\\n",(int)sizeof(%s));'%(s,s))
    for d in b.split(';'):
        d=' '.join(d.split())
        if not d: continue
        n=re.sub(r'^(const )?(unsigned (int|char)|\w+)\s*\*?\s*','',d)
        for x in n.split(','):
            x=x.strip().lstrip('*').strip(); x=re.sub(r'\[.*','',x)
            o.append('printf("F %s %s %%d %%d\\n",(int)offsetof(%s,%s),(int)sizeof(((%s*)0)->%s));'%(s,x,s,x,s,x))
o.append('unsigned h[2+GRC_LAYOUT_COUNT];h[0]=GRS_MAGIC;h[1]=GRC_API_VERSION;grcLayoutSizes(h+2);printf("H");for(int i=0;i<2+GRC_LAYOUT_COUNT;i++)printf(" %u",h[i]);printf("\\nG %d %d\\n",(int)sizeof(GrsSettings),GRS_ARRAYS);return 0;}')
open(out,'w').write('\n'.join(o))
