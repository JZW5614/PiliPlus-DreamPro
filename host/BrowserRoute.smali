.class public final Lcom/example/piliplus/browserprobe/BrowserRoute;
.super Ljava/lang/Object;

.method public static renderer(Landroid/view/View;)Ljava/lang/Object;
    .locals 1
    instance-of v0, p0, Lqq;
    if-eqz v0, :texture
    check-cast p0, Lqq;
    invoke-virtual {p0}, Lqq;->getAttachedRenderer()Lio/flutter/embedding/engine/renderer/e;
    move-result-object v0
    return-object v0
    :texture
    instance-of v0, p0, Lsq;
    if-eqz v0, :no_renderer
    check-cast p0, Lsq;
    invoke-virtual {p0}, Lsq;->getAttachedRenderer()Lio/flutter/embedding/engine/renderer/e;
    move-result-object v0
    return-object v0
    :no_renderer
    const/4 v0, 0x0
    return-object v0
.end method

.method public static current(Ljava/lang/Object;)Landroid/view/Surface;
    .locals 1
    check-cast p0, Lio/flutter/embedding/engine/renderer/e;
    iget-object v0, p0, Lio/flutter/embedding/engine/renderer/e;->c:Landroid/view/Surface;
    return-object v0
.end method

.method public static engine(Ljava/lang/Object;)Ljava/lang/Object;
    .locals 1
    check-cast p0, Lio/flutter/embedding/engine/renderer/e;
    iget-object v0, p0, Lio/flutter/embedding/engine/renderer/e;->a:Lio/flutter/embedding/engine/FlutterJNI;
    return-object v0
.end method

.method public static displayed(Ljava/lang/Object;)Z
    .locals 1
    check-cast p0, Lio/flutter/embedding/engine/renderer/e;
    iget-boolean v0, p0, Lio/flutter/embedding/engine/renderer/e;->d:Z
    return v0
.end method

.method public static replace(Ljava/lang/Object;Landroid/view/Surface;Landroid/view/Surface;II)Z
    .locals 2
    check-cast p0, Lio/flutter/embedding/engine/renderer/e;
    iget-object v0, p0, Lio/flutter/embedding/engine/renderer/e;->c:Landroid/view/Surface;
    if-ne v0, p1, :reject
    iget-object v0, p0, Lio/flutter/embedding/engine/renderer/e;->a:Lio/flutter/embedding/engine/FlutterJNI;
    invoke-virtual {v0}, Lio/flutter/embedding/engine/FlutterJNI;->isAttached()Z
    move-result v1
    if-eqz v1, :reject
    iput-object p2, p0, Lio/flutter/embedding/engine/renderer/e;->c:Landroid/view/Surface;
    invoke-virtual {v0, p2}, Lio/flutter/embedding/engine/FlutterJNI;->onSurfaceWindowChanged(Landroid/view/Surface;)V
    invoke-virtual {v0, p3, p4}, Lio/flutter/embedding/engine/FlutterJNI;->onSurfaceChanged(II)V
    invoke-virtual {v0}, Lio/flutter/embedding/engine/FlutterJNI;->scheduleFrame()V
    const/4 v0, 0x1
    return v0
    :reject
    const/4 v0, 0x0
    return v0
.end method

.method public static refreshViewport(Landroid/view/View;)V
    .locals 0
    check-cast p0, Lyq;
    invoke-virtual {p0}, Lyq;->e()V
    return-void
.end method

.method public static sendCinemaWake(Ljava/lang/Object;)V
    .locals 3
    check-cast p0, Lio/flutter/embedding/engine/renderer/e;
    iget-object v0, p0, Lio/flutter/embedding/engine/renderer/e;->a:Lio/flutter/embedding/engine/FlutterJNI;
    const-string v1, "dreampro/cinema_pointer/wake"
    const/4 v2, 0x0
    invoke-virtual {v0, v1, v2}, Lio/flutter/embedding/engine/FlutterJNI;->dispatchEmptyPlatformMessage(Ljava/lang/String;I)V
    return-void
.end method

.method public static sendCinemaSceneUnavailable(Ljava/lang/Object;)V
    .locals 3
    check-cast p0, Lio/flutter/embedding/engine/renderer/e;
    iget-object v0, p0, Lio/flutter/embedding/engine/renderer/e;->a:Lio/flutter/embedding/engine/FlutterJNI;
    const-string v1, "dreampro/cinema_scene/unavailable"
    const/4 v2, 0x0
    invoke-virtual {v0, v1, v2}, Lio/flutter/embedding/engine/FlutterJNI;->dispatchEmptyPlatformMessage(Ljava/lang/String;I)V
    return-void
.end method

.method public static redraw(Ljava/lang/Object;)V
    .locals 2
    check-cast p0, Lio/flutter/embedding/engine/renderer/e;
    iget-object v0, p0, Lio/flutter/embedding/engine/renderer/e;->a:Lio/flutter/embedding/engine/FlutterJNI;
    invoke-virtual {v0}, Lio/flutter/embedding/engine/FlutterJNI;->isAttached()Z
    move-result v1
    if-eqz v1, :done
    invoke-virtual {v0}, Lio/flutter/embedding/engine/FlutterJNI;->scheduleFrame()V
    :done
    return-void
.end method

.method public static disconnect(Ljava/lang/Object;Landroid/view/Surface;)V
    .locals 2
    check-cast p0, Lio/flutter/embedding/engine/renderer/e;
    iget-object v0, p0, Lio/flutter/embedding/engine/renderer/e;->c:Landroid/view/Surface;
    if-ne v0, p1, :done
    iget-object v0, p0, Lio/flutter/embedding/engine/renderer/e;->a:Lio/flutter/embedding/engine/FlutterJNI;
    invoke-virtual {v0}, Lio/flutter/embedding/engine/FlutterJNI;->isAttached()Z
    move-result v1
    if-eqz v1, :clear
    invoke-virtual {p0}, Lio/flutter/embedding/engine/renderer/e;->j()V
    goto :done
    :clear
    const/4 v0, 0x0
    iput-object v0, p0, Lio/flutter/embedding/engine/renderer/e;->c:Landroid/view/Surface;
    :done
    return-void
.end method
