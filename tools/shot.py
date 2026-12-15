import sys
from PIL import Image
d=open(sys.argv[1],'rb').read()
im=Image.new('RGB',(320,240)); px=im.load()
for i in range(320*240):
    c=d[2*i]|d[2*i+1]<<8
    px[i%320,i//320]=(((c>>11)&31)*255//31,((c>>5)&63)*255//63,(c&31)*255//31)
im.save(sys.argv[2])
