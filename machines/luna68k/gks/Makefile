# The GKS demos of UniOS, with gks.c in place of OMRON's library.
# In UniOS: put this folder in /usr/demo/gks as "lemu", then make.
LIBS = /usr/lib/libmmw.a -lgmw -lm

all: 3d graph

3d: ../3d.o gks.o
	cc -s -o 3d ../3d.o gks.o $(LIBS)

graph: ../graph.o gks.o
	cc -s -o graph ../graph.o gks.o $(LIBS)
