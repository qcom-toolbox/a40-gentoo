import re,glob,os
os.chdir(os.path.expanduser("~/.local/share/onboard/layouts"))
for f in glob.glob("Phone-*.svg"):
    s=open(f).read(); n=0
    for k in ("LFSH","RTRN"):
        m=re.search(r'<(\w+)\b[^<>]*\bid="%s"[^<>]*/>' % k, s)
        if m and ('id="%s_ansi"' % k) not in s:
            clone=m.group(0).replace('id="%s"' % k, 'id="%s_ansi"' % k)
            s=s[:m.end()]+"\n"+clone+s[m.end():]; n+=1
    open(f,"w").write(s); print(f,"added",n)
