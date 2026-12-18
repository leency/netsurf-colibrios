import io
r = io.open('_rule1.txt', encoding='utf-8').read().strip()
i = r.index('{')
decl = r[i+1:r.rindex('}')]
c = decl.replace('\\', '\\\\').replace('"', '\\"')
s = io.open('tftrans.c', encoding='utf-8').read()
anchor = '%d failure(s)'
i = s.rindex(anchor)
ls = s.rfind('\n\t', 0, i)
add = ('\n\n\tprintf("\\n-- paypal rule 1, full declaration list --\\n");\n'
       '\tchk_tf("' + c + '",\n\t\t\t\t\t\t   "3:0.769531,0.769531");\n')
s = s[:ls] + add + s[ls:]
io.open('tftrans.c', 'w', encoding='utf-8').write(s)
print('len', len(decl))
