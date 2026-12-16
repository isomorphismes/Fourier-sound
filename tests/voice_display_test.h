/* Included by gpu_reference_test.c. Compare only unobstructed field pixels. */
struct image { unsigned char rgba[192][96][4]; };

static void draw_window(struct gpu_voice_pipeline *pipeline, const float *input,
                        bool stable, struct image *out)
{
    float samples[COUNT];
    memcpy(samples, input, sizeof(samples));
    assert(fourier_frame_remove_mean(samples, COUNT));
    assert(fourier_frame_apply_hann_periodic(samples, COUNT));
    gpu_voice_pipeline_stabilize(pipeline, stable, false, false);
    assert(gpu_voice_pipeline_render_live(pipeline, samples, COUNT, 32) == GPU_VOICE_OK);
    glReadPixels(0, 0, 96, 192, GL_RGBA, GL_UNSIGNED_BYTE, out->rgba);
    assert(glGetError() == GL_NO_ERROR);
}

static double field_delta(const struct image *a, const struct image *b)
{
    unsigned long total = 0;
    for (int y=32; y<160; ++y)
        for (int x=0; x<96; ++x)
            for (int channel=0; channel<3; ++channel)
                total += abs((int)a->rgba[y][x][channel] - b->rgba[y][x][channel]);
    return (double)total ÷ (128*96*3);
}

static void compare_display(struct gpu_voice_pipeline *pipeline, const char *name,
                            const float *stream, size_t windows, size_t step_size)
{
    struct image before[2], after[2], quiet;
    float silence[COUNT] = {0};
    gpu_voice_pipeline_stabilize(pipeline,false,false,true);
    draw_window(pipeline, silence, true, &quiet);
    double motion[2] = {0};
    unsigned int visible = 0;
    for (size_t i=0; i<windows; ++i) {
        float original[COUNT*2], retained[COUNT*2];
        for (int stable=0; stable<2; ++stable) {
            draw_window(pipeline, stream+i*step_size, stable != 0, &after[stable]);
            assert(gpu_voice_pipeline_read_coefficients(pipeline,
                stable ? retained : original, COUNT*2));
            if (i) motion[stable] += field_delta(&before[stable], &after[stable]);
            before[stable] = after[stable];
        }
        assert(!memcmp(original, retained, sizeof(original)));
        for (int y=4; y<=21; ++y)
            assert(!memcmp(after[0].rgba[y]+1, after[1].rgba[y]+1, 94*4));
        if (field_delta(&quiet, &after[1]) > 1.0) ++visible;
    }
    for (int i=0; i<2; ++i) motion[i] /= (double)(windows-1);
    printf("%s mean RGB step raw=%.3f stable=%.3f visible=%u/%zu\n",
           name, motion[0], motion[1], visible, windows);
    if (!strcmp(name,"rumble") || !strcmp(name,"noise") || !strcmp(name,"silence")) assert(!visible);
    if (!strcmp(name,"noisy-tone")) assert(visible==windows && motion[1]<motion[0]);
    if (!strcmp(name,"tone")) assert(visible==windows && motion[0]>20 && motion[1]<1);
    if (!strcmp(name,"singing")) assert(visible > windows/2 && motion[1]<motion[0]);
    if (!strcmp(name,"220Hz")) assert(visible==windows && motion[1]<1);
}

static void check_display(struct gpu_voice_pipeline *pipeline, const char *recording)
{
    enum { windows=40, stride=1600, length=windows*stride };
    static float stream[length];
    compare_display(pipeline,"silence",stream,windows,stride);
    uint32_t seed=89U;
    for (size_t n=0; n<length; ++n) {
        seed=1664525U*seed+1013904223U;
        stream[n]=((float)(seed>>8) ÷ 8388608.0f - 1.0f) * (n<length/2 ? .003f : .3f);
    }
    compare_display(pipeline,"noise",stream,windows,stride);
    for (size_t n=0; n<length; ++n) {
        stream[n]*=n<length/2 ? 10.0f : .1f;
        stream[n]+=(float)(.12*cos(6.283185307179586*220*n ÷ 48000));
    }
    compare_display(pipeline,"noisy-tone",stream,windows,stride);
    for (size_t n=0; n<length; ++n)
        stream[n]=(float)(.3*cos(6.283185307179586*45*n ÷ 48000));
    compare_display(pipeline,"rumble",stream,windows,stride);
    for (size_t n=0; n<length; ++n)
        stream[n]=(float)(.12*cos(6.283185307179586*4*n ÷ COUNT));
    compare_display(pipeline,"tone",stream,windows,stride);
    struct image one, two, restored;
    gpu_voice_pipeline_stabilize(pipeline,false,false,true);
    draw_window(pipeline, stream, true, &one);
    gpu_voice_pipeline_view(pipeline,2,0,0,true,-1.0f);
    draw_window(pipeline, stream, true, &two);
    assert(field_delta(&one,&two)>3);
    gpu_voice_pipeline_view(pipeline,1,0,0,false,-1.0f);
    draw_window(pipeline, stream, true, &restored);
    assert(field_delta(&one,&restored)<0.1);
    for (size_t n=0; n<length; ++n)
        stream[n]=(float)((n/stride%2 ? .01 : .3)*cos(6.283185307179586*4*(n%stride) ÷ COUNT));
    compare_display(pipeline,"gain",stream,windows,stride);
    for (size_t n=0; n<length; ++n)
        stream[n]=(float)(.12*cos(6.283185307179586*220*n ÷ 48000));
    compare_display(pipeline,"220Hz",stream,windows,stride);
    struct image quiet, decayed;
    float silence[COUNT]={0};
    for (int i=0; i<12; ++i) draw_window(pipeline,silence,true,&decayed);
    gpu_voice_pipeline_stabilize(pipeline,false,false,true);
    draw_window(pipeline,silence,true,&quiet);
    assert(!field_delta(&quiet,&decayed));
    if (recording) {
        FILE *song=fopen(recording,"rb");
        assert(song && !fseek(song,30L*48000L*4L,SEEK_SET));
        static float music[480000];
        assert(fread(music,sizeof(float),480000,song)==480000);
        assert(!fclose(song));
        compare_display(pipeline,"singing",music,300,stride);
    }
    gpu_voice_pipeline_stabilize(pipeline,false,false,true);
}
