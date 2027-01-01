/* Reusable GPU index stream. Widening words avoids D3D11's implicit R16 strip
 * restart at 0xffff, which is a valid Xbox vertex index. Fan/quad conversion
 * changes index topology only; live vertices remain in their native buffers. */
static ID3D11Buffer *pilot_index_buffer;
static uint32_t *pilot_index_shadow,*pilot_index_work;
static unsigned pilot_index_capacity,pilot_index_words;
static void pilot_index_stream_close(void)
{
    if(pilot_index_buffer)ID3D11Buffer_Release(pilot_index_buffer);
    free(pilot_index_shadow);free(pilot_index_work);
    pilot_index_buffer=NULL;pilot_index_shadow=pilot_index_work=NULL;
    pilot_index_capacity=pilot_index_words=0;
}
static uint32_t pilot_index_word(const unsigned char *data,unsigned index)
{return (uint32_t)data[index*2]|((uint32_t)data[index*2+1]<<8);}
/* A draw can borrow an unaligned range with no resource length, and guest
 * code can modify that storage without a lock/unlock API. Compare all bytes
 * at consumption, after the callback barrier. Bounds, captures and the GPU
 * then use the same snapshot under the graphics lock. A new submission,
 * including one at a recycled address, must prove its contents again.
 *
 * Separate small and large meshes so a common short draw cannot evict
 * the largest conversions. Each size class owns at most 1M source words.
 * Across all three, snapshots take at most 6 MiB and immutable indices
 * 36 MiB (worst case all fans). Only a repeat creates a GPU buffer. */
enum { PILOT_INDEX_WAYS=8, PILOT_INDEX_LIMIT=32768 };
struct PilotIndexSource {
    unsigned count,low,high,primitive,flat_quad,seen;
    uint64_t last_use;
    ID3D11Buffer *buffer;
    unsigned char *bytes;
};
struct PilotIndexSet {struct PilotIndexSource ways[PILOT_INDEX_WAYS];};
enum { PILOT_INDEX_SMALL=128, PILOT_INDEX_MEDIUM=32, PILOT_INDEX_LARGE=4,
       PILOT_INDEX_SETS=PILOT_INDEX_SMALL+PILOT_INDEX_MEDIUM+PILOT_INDEX_LARGE };
static struct PilotIndexSet pilot_index_sets[PILOT_INDEX_SETS];
static uint64_t pilot_index_serial;

static void pilot_index_close(void)
{
    pilot_index_stream_close();
    for(unsigned i=0;i<PILOT_INDEX_SETS;++i)for(unsigned j=0;j<PILOT_INDEX_WAYS;++j) {
        struct PilotIndexSource *s=&pilot_index_sets[i].ways[j];
        if(s->buffer)ID3D11Buffer_Release(s->buffer);
        free(s->bytes);memset(s,0,sizeof(*s));
    }
}

static struct PilotIndexSet *pilot_index_set(const unsigned char *data,unsigned count)
{
    /* Samples select the set only. Neither samples nor addresses prove reuse. */
    uint32_t key=count*0x9e3779b1u+pilot_index_word(data,0);
    key=(key^pilot_index_word(data,count/2))*0x85ebca6bu;
    key=(key^pilot_index_word(data,count-1))*0xc2b2ae35u;
    key^=key>>16;
    if(count<=1024)return &pilot_index_sets[key%PILOT_INDEX_SMALL];
    if(count<=4096)return &pilot_index_sets[PILOT_INDEX_SMALL+key%PILOT_INDEX_MEDIUM];
    return &pilot_index_sets[PILOT_INDEX_SMALL+PILOT_INDEX_MEDIUM+key%PILOT_INDEX_LARGE];
}

const void *pilot_gfx_index_source(const void *data,unsigned count,unsigned *low,unsigned *high)
{
    struct PilotIndexSource *s=NULL;
    if(count && count<=PILOT_INDEX_LIMIT) {
        struct PilotIndexSet *set=pilot_index_set(data,count);
        struct PilotIndexSource *victim=&set->ways[0];
        for(unsigned i=0;i<PILOT_INDEX_WAYS;++i) {
            s=&set->ways[i];
            if(s->last_use<victim->last_use)victim=s;
            if(s->count!=count || memcmp(s->bytes,data,count*2))continue;
            s->last_use=++pilot_index_serial;
            *low=s->low;*high=s->high;
            s->seen=1;
            pilot_cost_add(COST_INDEX_BOUNDS_HITS,1);
            return s->bytes;
        }
        /* Allocate a slot once, on demand. Its capacity is fixed by the set. */
        s=victim;
        if(!s->bytes)s->bytes=malloc(2u*(count<=1024?1024:count<=4096?4096:PILOT_INDEX_LIMIT));
        if(s->bytes) {
            if(s->buffer)ID3D11Buffer_Release(s->buffer);
            s->buffer=NULL;s->count=count;s->seen=0;s->primitive=0;
            s->last_use=++pilot_index_serial;
            memcpy(s->bytes,data,count*2);data=s->bytes;
        } else s=NULL;
    }
    unsigned min_word=UINT16_MAX,max_word=0;
    for(unsigned i=0;i<count;++i) {
        unsigned value=pilot_index_word(data,i);
        if(value<min_word)min_word=value;
        if(value>max_word)max_word=value;
    }
    if(s){s->low=min_word;s->high=max_word;}
    *low=min_word;*high=max_word;
    return data;
}

static int32_t pilot_index_prepare(unsigned primitive,const void *data,unsigned count,int flat_quad,
                                   unsigned *words,ID3D11Buffer **binding)
{
    if(!data || !count)return E_INVALIDARG;
    uint64_t needed=primitive==7?(uint64_t)(count-2)*3:
        primitive==8 && !flat_quad?(uint64_t)count/4*6:count;
    if(needed>64u*1024*1024/4)return E_NOTIMPL;
    struct PilotIndexSource *promote=NULL;
    if(count<=PILOT_INDEX_LIMIT) {
        struct PilotIndexSet *set=pilot_index_set(data,count);
        for(unsigned i=0;i<PILOT_INDEX_WAYS;++i) {
            struct PilotIndexSource *s=&set->ways[i];
            /* Accept only the exact snapshot returned above. Direct host
             * submissions can also pass arbitrary U16 bytes to this API. */
            if(s->bytes!=data || s->count!=count)continue;
            if(!s->seen){s->primitive=primitive;s->flat_quad=flat_quad;break;}
            if(s->primitive!=primitive || s->flat_quad!=(unsigned)flat_quad)break;
            if(!s->buffer){promote=s;break;}
            *binding=s->buffer;*words=(unsigned)needed;
            pilot_cost_add(COST_INDEX_HITS,1);pilot_cost_add(COST_INDEX_REUSED_WORDS,needed);
            return S_OK;
        }
    }
    if(needed>pilot_index_capacity) {
        unsigned capacity=pilot_index_capacity?pilot_index_capacity:256;
        while(capacity<needed)capacity*=2;
        D3D11_BUFFER_DESC desc={0};desc.ByteWidth=capacity*4;desc.Usage=D3D11_USAGE_DEFAULT;desc.BindFlags=D3D11_BIND_INDEX_BUFFER;
        ID3D11Buffer *buffer=NULL;HRESULT result=ID3D11Device_CreateBuffer(d3d8_GetD3D11Device(),&desc,NULL,&buffer);
        if(FAILED(result))return result;
        uint32_t *shadow=malloc((size_t)capacity*4),*work=malloc((size_t)capacity*4);
        if(!shadow || !work){free(shadow);free(work);ID3D11Buffer_Release(buffer);return E_OUTOFMEMORY;}
        pilot_index_stream_close();pilot_index_buffer=buffer;pilot_index_shadow=shadow;pilot_index_work=work;pilot_index_capacity=capacity;
    }
    const unsigned char *source=data;unsigned at=0;
    if(primitive==7)for(unsigned i=0;i<count-2;++i) {
        pilot_index_work[at++]=pilot_index_word(source,i+1);pilot_index_work[at++]=pilot_index_word(source,i+2);
        pilot_index_work[at++]=pilot_index_word(source,0);
    } else if(primitive==8 && !flat_quad)for(unsigned i=0;i<count;i+=4) {
        static const unsigned offsets[]={0,1,2,0,2,3};
        for(unsigned j=0;j<6;++j)pilot_index_work[at++]=pilot_index_word(source,i+offsets[j]);
    } else for(unsigned i=0;i<count;++i)pilot_index_work[at++]=pilot_index_word(source,i);
    if(at!=needed)pilot_d3d_backend_stop("index topology extent disagreement");
    pilot_cost_add(COST_INDEX_BUILDS,1);pilot_cost_add(COST_INDEX_WORDS,at);
    if(promote) {
        D3D11_BUFFER_DESC desc={0};desc.ByteWidth=at*4;desc.Usage=D3D11_USAGE_IMMUTABLE;
        desc.BindFlags=D3D11_BIND_INDEX_BUFFER;
        D3D11_SUBRESOURCE_DATA initial={pilot_index_work,0,0};
        if(SUCCEEDED(ID3D11Device_CreateBuffer(d3d8_GetD3D11Device(),&desc,&initial,&promote->buffer))) {
            *binding=promote->buffer;*words=at;
            pilot_cost_add(COST_INDEX_PROMOTIONS,1);
            return S_OK;
        }
        /* Optional storage failure keeps the working dynamic path and
         * avoids retrying the allocation on every draw of this topology. */
        promote->primitive=0;
    }
    if(at!=pilot_index_words || memcmp(pilot_index_shadow,pilot_index_work,(size_t)at*4)) {
        D3D11_BOX box={0,0,0,at*4,1,1};
        ID3D11DeviceContext_UpdateSubresource(d3d8_GetD3D11Context(),(ID3D11Resource*)pilot_index_buffer,0,&box,pilot_index_work,0,0);
        memcpy(pilot_index_shadow,pilot_index_work,(size_t)at*4);pilot_index_words=at;
    }
    *binding=pilot_index_buffer;*words=at;return S_OK;
}
