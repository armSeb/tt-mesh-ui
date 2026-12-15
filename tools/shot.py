import sys
from PIL import Image
# fb.raw from `tt-mesh-ui --sim`: RGB565, 320x240 (ONE) or 480x272 (XL), told apart by size
d=open(sys.argv[1],'rb').read()
W,H=(480,272) if len(d)>=480*272*2 else (320,240)
im=Image.new('RGB',(W,H)); px=im.load()
for i in range(W*H):
    c=d[2*i]|d[2*i+1]<<8
    px[i%W,i//W]=(((c>>11)&31)*255//31,((c>>5)&63)*255//63,(c&31)*255//31)
im.save(sys.argv[2])
