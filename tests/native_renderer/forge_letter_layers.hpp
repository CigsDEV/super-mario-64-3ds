// The visual harness calls this after both LCDs were read, with rendering
// paused. Capture only the DS texels adjacent to the visible upper seam.
static bool save_letter_layers(std::uint64_t frame) {
    if(!bridge || !worker || worker->job.frame!=frame)return false;
    const auto& job=worker->job;
    auto* geometry=static_cast<ntr::Framebuffer*>(std::malloc(sizeof(ntr::Framebuffer)));
    const bool have_geometry=geometry && job.geometry &&
        runtime->renderer.capture_geometry(job.three,&geometry->px[0][0],256*192)==Error::none;
    FILE* f=std::fopen(FT_OUTPUT "/letter-layers.csv","wb");
    bool ok=f && std::fputs("frame,x,y,three_top,base_valid,front_visible,extend_base,extend_front,geometry_available,base_argb,front_argb,geometry_argb\n",f)>=0;
    for(unsigned y=0;y<8 && ok;++y)for(unsigned x=0;x<256 && ok;++x){
        if(x>=12 && x<244)continue;
        ok=std::fprintf(f,"%llu,%u,%u,%d,%u,%u,%u,%u,%u,%08lx,%08lx,%08lx\n",
            static_cast<unsigned long long>(frame),x,y,int(job.three==Screen::top),
            unsigned(worker->a_valid && job.a_has_2d),unsigned(worker->front_any && job.geometry && job.a_has_2d),
            unsigned(worker->a_extend),unsigned(worker->front_extend),unsigned(have_geometry),
            static_cast<unsigned long>(bridge->back.px[y][x]),static_cast<unsigned long>(bridge->front.px[y][x]),
            static_cast<unsigned long>(have_geometry?geometry->px[y][x]:0))>0;
    }
    std::free(geometry);
    return f && std::fclose(f)==0 && ok;
}
