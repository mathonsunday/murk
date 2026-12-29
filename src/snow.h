// Marine snow: drifting specks stored once as moving objects and drawn over the decoded video.
// Shared by both programs. All drawing is in integers, so it is exact.
#define NSG 8       // speck sizes
#define NAM 32      // brightness steps
#define KMAX 64     // path corners per speck
#define NLEN 6
static const int SLEN[NLEN]={2,4,8,16,32,64};
static const double SGV[NSG]={0.6,0.8,1.05,1.4,1.85,2.45,3.2,4.2};
typedef struct {int t0,n,sg,nk; int16_t kt[KMAX],kx[KMAX],ky[KMAX]; int8_t ka[KMAX];} Speck; // corners: frame, half-pixel position, brightness
static int GL[NSG][16][33],GR[NSG],AMP[NAM];
static void snow_init(void){for(int s=0;s<NSG;s++){GR[s]=MIN(16,(int)(3*SGV[s])+1);for(int f=0;f<16;f++)for(int i=-16;i<=16;i++){double d=i-f/16.0;GL[s][f][i+16]=AB(i)>GR[s]+(i>0)?0:(int)(256*xexp(-d*d/(2*SGV[s]*SGV[s]))+0.5);}}
  for(int i=0;i<NAM;i++)AMP[i]=(int)(6*xexp(i*0.69314718055994530942/4)+0.5);}
static inline int rdiv(int a,int b){return a>=0?(a+b/2)/b:-((-a+b/2)/b);}
static int seg_at(const Speck*p,int t){int k=0;while(k+2<p->nk&&p->kt[k+1]<=t)k++;return k;}
static void speck_at(const Speck*p,int t,int*x,int*y,int*a){ // position in 1/16 pixel, brightness in 10-bit steps
  if(p->nk<2){*x=p->kx[0]*8;*y=p->ky[0]*8;*a=AMP[p->ka[0]];return;}
  int k=seg_at(p,t),d=p->kt[k+1]-p->kt[k],u=t-p->kt[k];
  *x=rdiv((p->kx[k]*(d-u)+p->kx[k+1]*u)*8,d);*y=rdiv((p->ky[k]*(d-u)+p->ky[k+1]*u)*8,d);*a=rdiv(AMP[p->ka[k]]*(d-u)+AMP[p->ka[k+1]]*u,d);}
static void speck_draw(const Speck*p,int t,int*o){ // adds to a W x H picture in 1/64 steps
  int x,y,a;speck_at(p,t,&x,&y,&a);int X=x>>4,Y=y>>4,r=GR[p->sg]+1;const int*gx=GL[p->sg][x&15]+16,*gy=GL[p->sg][y&15]+16;
  for(int j=MAX(-r,-Y);j<=r&&Y+j<H;j++){int b=a*gy[MIN(j,16)];if(!b)continue;for(int i=MAX(-r,-X);i<=r&&X+i<W;i++)o[(Y+j)*W+X+i]+=(b*gx[MIN(i,16)]+512)>>10;}}
static void snow_frame(const Speck*s,int n,int t,int*o){memset(o,0,sizeof(int)*W*H);for(int i=0;i<n;i++)if(t>=s[i].t0&&t<s[i].t0+s[i].n)speck_draw(&s[i],t,o);for(int i=0;i<W*H;i++)o[i]=(o[i]+32)>>6;}
static int snumx(Coder*c,int ctx,int v){int a=num(c,E_SNOW,ctx,AB(v));return a&&raw(c,v<0)?-a:a;}
static int rawn(Coder*c,int v,int n){int r=0;for(int i=n-1;i>=0;i--)r=r*2+raw(c,(v>>i)&1);return r;}
static int sym(Coder*c,int sel,int base,int ctx,int v,int nb){int m=1;for(int i=nb-1;i>=0;i--)m=m*2+BIT(c,E_SNOW,sel,(v>>i)&1,base+m,base+(1<<nb)*(1+ctx)+m);return m-(1<<nb);}
// first path piece is predicted from the nearest speck already coded: neighbours drift together
static void drift(const Speck*s,int n,int t,int x,int y,int len,int*dx,int*dy){int b=1<<30,j=-1;
  for(int i=0;i<n;i++){const Speck*p=&s[i];if(p->nk<2||t<p->t0||t>=p->t0+p->n)continue;int u,v,a;speck_at(p,t,&u,&v,&a);u=(u>>3)-x;v=(v>>3)-y;int d=u*u+v*v;if(d<b){b=d;j=i;}}
  *dx=*dy=0;if(j>=0){const Speck*p=&s[j];int k=seg_at(p,t),d=p->kt[k+1]-p->kt[k];*dx=rdiv((p->kx[k+1]-p->kx[k])*len,d);*dy=rdiv((p->ky[k+1]-p->ky[k])*len,d);}}
static int snow_syntax(Coder*c,Speck**ps,int n){ // specks sorted by first frame, then height
  n=rawn(c,n,16);if(c->mode==DEC)*ps=calloc(n+1,sizeof(Speck));int bx=ilog2(2*W+127)+1,by=ilog2(2*H+127)+1,pt=0,py=0,la=0,ls=0;
  for(int i=0;i<n;i++){Speck*p=&(*ps)[i],z=*p;int d=num(c,E_SNOW,0,z.t0-pt);z.t0=pt+d;pt=z.t0;
    if(d||!i)z.ky[0]=rawn(c,z.ky[0]+64,by)-64;else z.ky[0]=py+num(c,E_SNOW,1,z.ky[0]-py);py=z.ky[0];
    z.kx[0]=rawn(c,z.kx[0]+64,bx)-64;int left=N-z.t0;
    int whole=BIT(c,E_SNOW,2,z.n==left,0,1+(z.t0==0));if(whole)z.n=left;else z.n=1+num(c,E_SNOW,2,z.n-1);
    z.sg=sym(c,3,20,ls,z.sg,3);ls=z.sg;z.ka[0]=sym(c,4,100,la>>2,z.ka[0],5);la=z.ka[0];z.kt[0]=z.t0;
    int end=z.t0+z.n-1,k=0,nk=z.nk,pl=0;z.nk=1;
    while(z.kt[k]<end&&k+1<KMAX){int l=0,rem=end-z.kt[k];if(c->mode!=DEC){int g=z.kt[k+1]-z.kt[k];while(SLEN[l]<g)l++;}
      int mx=0;while(mx<NLEN-1&&SLEN[mx]<rem)mx++;int q=0;while(q<mx&&BIT(c,E_SNOW,5,l>q,400+pl*8+q,400+mx*8+q))q++;l=q;pl=l;int len=MIN(SLEN[l],rem),dx,dy;
      if(k){int g=z.kt[k]-z.kt[k-1];dx=rdiv((z.kx[k]-z.kx[k-1])*len,g);dy=rdiv((z.ky[k]-z.ky[k-1])*len,g);}else drift(*ps,i,z.t0,z.kx[0],z.ky[0],len,&dx,&dy);
      int cx=3+l+(k?6:0);z.kx[k+1]=z.kx[k]+dx+snumx(c,cx,z.kx[k+1]-z.kx[k]-dx);z.ky[k+1]=z.ky[k]+dy+snumx(c,cx,z.ky[k+1]-z.ky[k]-dy);
      z.ka[k+1]=clampi(z.ka[k]+snumx(c,15+MIN(l,3),z.ka[k+1]-z.ka[k]),0,NAM-1);z.kt[k+1]=z.kt[k]+len;k++;z.nk=k+1;}
    if(c->mode!=DEC&&nk!=z.nk){fprintf(stderr,"speck path mismatch %d %d\n",nk,z.nk);exit(3);}
    *p=z;}
  return n;}
