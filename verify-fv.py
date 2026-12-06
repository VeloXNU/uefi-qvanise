from pathlib import Path
import hashlib,json,lzma,struct,uuid
def sha(d): return hashlib.sha256(d).hexdigest()
root=Path(__file__).resolve().parent
def parse(path):
 data=path.read_bytes();gid=uuid.UUID('ee4e5898-3914-4259-9d6e-dc7bd79403cf').bytes_le
 assert data.count(gid)==1
 i=data.index(gid);s=i-4;n=int.from_bytes(data[s:s+3],'little');off=struct.unpack_from('<H',data,i+16)[0]
 assert data[s+3]==2 and 24<=off<=n and s+n<=len(data)
 dd=lzma.LZMADecompressor(format=lzma.FORMAT_ALONE);nested=dd.decompress(data[s+off:s+n]);assert dd.eof
 result={}
 for key,v in {'DarwinBoot':'1B64AF87-8415-4B57-9B16-680D70913B9F','Nt01ProbeBds':'DAD8146B-D036-44E5-8FF2-955D487C253D'}.items():
  g=uuid.UUID(v).bytes_le;items=[]
  for start in range(len(nested)):
   if not nested.startswith(g,start) or nested[start+18] not in (7,9): continue
   limit=start+int.from_bytes(nested[start+20:start+23],'little');j=start+24
   while j+4<=limit:
    size=int.from_bytes(nested[j:j+3],'little')
    assert 4<=size<=limit-j
    if nested[j+3]==0x10: items.append(nested[j+4:j+size])
    j+=(size+3)&~3
  assert len(items)==1 and items[0][:2]==b'MZ',(key,len(items))
  result[key]=items[0]
 return result
import os,sys
release=Path(sys.argv[1]).resolve() if len(sys.argv)>1 else root/'release'
_ref_env=os.environ.get('NT01_FV_BASELINE')
if _ref_env:
 baseline=Path(_ref_env)
elif (root.parent/'vendor'/'reference-fv-baseline').exists():
 baseline=(root.parent/'vendor'/'reference-fv-baseline').resolve()
else:
 baseline=root.parents[2]/'artifacts/a5-contiguous-348.gktwJXsp'
new=parse(release/'SILICIUM_UEFI.fd');old=parse(baseline/'SILICIUM_UEFI.fd')
assert new['DarwinBoot']==(release/'DarwinBoot.efi').read_bytes()
assert old['DarwinBoot']==(baseline/'DarwinBoot.efi').read_bytes()
assert new['Nt01ProbeBds']==(release/'Nt01ProbeBds.efi').read_bytes()
new_text=new['DarwinBoot'];assert b'DARWINBOOT: hand-off' in new_text and b'\x0cDARWINBOOT: hand-off' not in new_text and b'A green bar across the top' not in new_text
result={'fd':sha((release/'SILICIUM_UEFI.fd').read_bytes()),'map':sha((release/'FVMAIN_COMPACT.Fv.map').read_bytes()),'nested_pe32':{k:{'size':len(v),'sha256':sha(v),'baseline':sha(old[k]),'matches_build':True} for k,v in new.items()}}
print(json.dumps(result,indent=2))
